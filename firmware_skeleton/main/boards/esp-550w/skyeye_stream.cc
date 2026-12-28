// ============================================================================
// 文件：skyeye_stream.cc
// 模块：天眼 MJPEG 推流服务实现
// 职责：启动独立 HTTP 服务，循环抓取 OV2640 JPEG 帧并写入 multipart/x-mixed-replace 响应，
//       同时提供快照、状态、五档清晰度切换与观看页。
// 依据：MJPEG over HTTP 标准边界帧格式；官方内测更新说明「五档清晰度」「推流稳定性：
//       启动时序修复 + 无效连接自动回收 + 前端超时/重连退避 + 无人看时自动降速」。
// 依赖：skyeye_stream.h、skyeye_presets.h、camera_config.h、esp_http_server.h、lwip/sockets.h、nvs.h。
// 注意：
//   - 客户端断开或 Stop() 后必须立即退出循环；每个 fb 复制后立即归还；
//   - 最多 2 个流客户端，避免帧缓冲和带宽耗尽；
//   - 无人观看时推流循环不存在（0 抓帧/0 带宽），等效于自动降速到停采；
//   - 每帧发送中断开检测（socket peek + 发送超时），僵死连接自动回收计数。
// ============================================================================
#include "skyeye_stream.h"
#include "config.h"
#include "camera_config.h"
#include "camera_limits.h"

#include <esp_log.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <nvs.h>
// ESP-IDF v6 已移除独立 mdns 组件：默认关闭，用 IP 访问；定义 CONFIG_ESP_550W_HAS_LEGACY_MDNS=1 可启用
#if defined(CONFIG_ESP_550W_HAS_LEGACY_MDNS)
#include <mdns.h>
#endif
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lwip/sockets.h>

#include <cJSON.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>

#define TAG "SkyEyeStream"

namespace {

// MJPEG 边界串。浏览器根据该边界拆分每一张 JPEG。
constexpr const char* kBoundary = "mossframe";

// NVS：复用摄像头配置命名空间，单独保存天眼清晰度偏好
constexpr const char* kCamNvsNs = "moss_cam";
constexpr const char* kKeyPreset = "sky_preset";

// 连接健康检测：连续这么久没有任何一帧成功发出，判定为僵死连接并回收
constexpr int64_t kClientSendTimeoutMs = 20000;

// 简易观看页：自带五档清晰度切换 + 超时看门狗 + 指数退避重连，不依赖任何外部 CDN。
constexpr const char* kViewerHtml = R"MOSS_VIEWER(<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>MOSS 550W · 天眼</title>
<style>
:root{color-scheme:dark;--bg:#08090b;--ink:#f5f5f7;--muted:#8e8e93;--line:#222428;--accent:#0a84ff;--ok:#30d158;--warn:#ff9f0a}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--ink);font:14px -apple-system,BlinkMacSystemFont,"PingFang SC","Microsoft YaHei",sans-serif}
header{display:flex;align-items:center;gap:12px;padding:14px 18px;border-bottom:1px solid var(--line)}
header h1{font-size:16px;margin:0;font-weight:600;letter-spacing:.02em}
.dot{width:8px;height:8px;border-radius:50%;background:var(--warn);box-shadow:0 0 8px currentColor}
.dot.live{background:var(--ok)}.dot.off{background:#ff453a}
main{max-width:960px;margin:18px auto;padding:0 14px}
.stage{position:relative;border-radius:16px;overflow:hidden;background:#000;border:1px solid var(--line)}
.stage img{width:100%;display:block;min-height:180px;background:#000}
.overlay{position:absolute;inset:0;display:flex;align-items:center;justify-content:center;flex-direction:column;gap:6px;background:rgba(0,0,0,.62);color:var(--muted);font-size:13px;transition:opacity .2s}
.overlay.hide{opacity:0;pointer-events:none}
.quality{display:flex;flex-wrap:wrap;gap:8px;margin:14px 0 8px}
.quality button{flex:1 1 96px;padding:9px 10px;border-radius:12px;border:1px solid var(--line);background:#141518;color:var(--ink);font:inherit;cursor:pointer;transition:background .15s,border-color .15s}
.quality button:hover{background:#1c1e22}
.quality button.on{border-color:var(--accent);background:rgba(10,132,255,.18);color:#8ec5ff}
.row{display:flex;align-items:center;justify-content:space-between;gap:10px;color:var(--muted);font-size:12px;margin-top:10px;flex-wrap:wrap}
.row a{color:var(--accent);text-decoration:none}
.btn{padding:7px 12px;border-radius:10px;border:1px solid var(--line);background:#141518;color:var(--ink);font:inherit;font-size:12px;cursor:pointer}
.hint{color:var(--muted);font-size:12px;line-height:1.6;margin-top:10px}
</style>
</head>
<body>
<header><span class="dot off" id="dot"></span><h1>MOSS 550W · 天眼实时画面</h1></header>
<main>
  <div class="stage">
    <img id="video" alt="天眼实时画面">
    <div class="overlay" id="overlay"><span id="ovTitle">正在连接视频流…</span><span id="ovSub">请稍候</span></div>
  </div>
  <div class="quality" id="quality" role="group" aria-label="清晰度">
    <button data-preset="0">极速</button>
    <button data-preset="1">流畅</button>
    <button data-preset="2">跟随同档</button>
    <button data-preset="3">高清</button>
    <button data-preset="4">超清</button>
  </div>
  <div class="row">
    <span id="meta">读取状态…</span>
    <span><a href="/snapshot" target="_blank">当前快照</a> · <a href="/status" target="_blank">状态 JSON</a></span>
    <button class="btn" id="retry">立即重连</button>
  </div>
  <div class="hint">画面超过 8 秒无更新会自动重连，失败后按 2s → 4s → 8s → 15s 逐步退避；切换清晰度会重新建立视频流。无人观看时设备自动停止抓帧以节省算力。</div>
</main>
<script>
(function(){
  const img=document.getElementById('video');
  const overlay=document.getElementById('overlay');
  const ovTitle=document.getElementById('ovTitle');
  const ovSub=document.getElementById('ovSub');
  const dot=document.getElementById('dot');
  const meta=document.getElementById('meta');
  const buttons=[...document.querySelectorAll('#quality button')];
  let backoff=2000;            // 初始重连间隔（毫秒），失败后指数增长
  let retryTimer=0;
  let lastFrame=Date.now();    // 最近一次画面成功加载时间（用于超时看门狗）
  let loading=false;
  let preset=null;

  function setState(kind,title,sub){
    dot.className='dot '+(kind==='live'?'live':kind==='off'?'off':'');
    overlay.classList.toggle('hide',kind==='live');
    if(title) ovTitle.textContent=title;
    if(sub!==undefined) ovSub.textContent=sub;
  }
  function scheduleReconnect(reason){
    if(retryTimer) return;
    loading=false;
    setState('off','视频流已断开',reason+'，'+Math.round(backoff/1000)+' 秒后重连');
    retryTimer=setTimeout(function(){
      retryTimer=0;
      backoff=Math.min(backoff*2,15000);
      connect();
    },backoff);
  }
  function connect(){
    if(loading) return;
    loading=true;
    lastFrame=Date.now();
    setState('idle','正在连接视频流…','请稍候');
    img.src='/stream?t='+Date.now();
  }
  img.addEventListener('load',function(){
    loading=false;
    backoff=2000;                // 成功加载后重置退避
    lastFrame=Date.now();
    setState('live');
  });
  img.addEventListener('error',function(){ scheduleReconnect('连接错误'); });
  // 看门狗：MJPEG 连接卡死（无 onerror）时主动断开重连
  setInterval(function(){
    if(loading && Date.now()-lastFrame>10000){ scheduleReconnect('画面超时'); }
    if(!loading && !retryTimer && Date.now()-lastFrame>12000){ scheduleReconnect('画面长时间无更新'); }
  },2000);
  document.getElementById('retry').addEventListener('click',function(){
    if(retryTimer){ clearTimeout(retryTimer); retryTimer=0; }
    backoff=2000; loading=false; connect();
  });
  async function refreshStatus(){
    try{
      const r=await fetch('/status',{cache:'no-store'});
      if(!r.ok) return;
      const s=await r.json();
      if(s.preset!==undefined && preset===null){ preset=s.preset; markPreset(preset); }
      const eff=s.effective_fps!==undefined ? s.effective_fps : s.fps;
      meta.textContent='清晰度 '+(s.preset_label||'—')+' · '+(s.width||'—')+'×'+(s.height||'—')+' · '+(eff||0)+' fps · 客户端 '+(s.clients??0);
    }catch(e){ meta.textContent='状态读取失败'; }
  }
  function markPreset(id){
    buttons.forEach(function(b){ b.classList.toggle('on', Number(b.dataset.preset)===id); });
  }
  buttons.forEach(function(b){
    b.addEventListener('click',async function(){
      const id=Number(b.dataset.preset);
      try{
        const r=await fetch('/quality?preset='+id,{method:'POST'});
        if(!r.ok) throw new Error('HTTP '+r.status);
        preset=id; markPreset(id);
        refreshStatus();
        // 分辨率/帧率变化后重新建立视频连接
        if(retryTimer){ clearTimeout(retryTimer); retryTimer=0; }
        loading=false; backoff=2000; connect();
      }catch(e){ meta.textContent='切换失败：'+e.message; }
    });
  });
  refreshStatus();
  setInterval(refreshStatus,3000);
  connect();
})();
</script>
</body>
</html>)MOSS_VIEWER";

constexpr size_t kMaxStreamClients = 2;

// 当前客户端离开时自动递减；即使发送失败或客户端主动断开也不会泄漏计数。
class ClientGuard {
public:
    explicit ClientGuard(std::atomic<size_t>& count) : count_(count) {}
    ~ClientGuard() {
        const size_t previous = count_.fetch_sub(1, std::memory_order_acq_rel);
        (void)previous;
    }
    ClientGuard(const ClientGuard&) = delete;
    ClientGuard& operator=(const ClientGuard&) = delete;
private:
    std::atomic<size_t>& count_;
};

// 检查对端 socket 是否仍连接：MSG_PEEK 读到 0 表示对端已关闭。
// 返回 false 时上层立即退出循环释放摄像头与客户端计数，避免僵死连接占名额。
bool IsSocketAlive(int sock) {
    if (sock < 0) return true;   // 取不到 fd 时不误判
    char c = 0;
    const int r = recv(sock, &c, 1, MSG_PEEK | MSG_DONTWAIT);
    if (r == 0) return false;                       // 对端正常关闭（FIN）
    if (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
        return false;                               // 连接被重置等错误
    }
    return true;
}

} // namespace

SkyEyeStreamServer& SkyEyeStreamServer::GetInstance() {
    static SkyEyeStreamServer instance;
    return instance;
}

// ---------------------------------------------------------------------------
// 五档清晰度持久化与切换
// ---------------------------------------------------------------------------
void SkyEyeStreamServer::LoadSavedPreset() {
    nvs_handle_t h;
    if (nvs_open(kCamNvsNs, NVS_READONLY, &h) != ESP_OK) return;
    uint8_t saved = 0;
    if (nvs_get_u8(h, kKeyPreset, &saved) == ESP_OK && skyeye_presets::IsValid(saved)) {
        preset_.store(static_cast<int>(saved), std::memory_order_release);
    }
    nvs_close(h);
}

void SkyEyeStreamServer::SavePreset(int preset) const {
    nvs_handle_t h;
    if (nvs_open(kCamNvsNs, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_u8(h, kKeyPreset, static_cast<uint8_t>(preset)) == ESP_OK) {
        nvs_commit(h);
    }
    nvs_close(h);
}

esp_err_t SkyEyeStreamServer::ApplyPresetLocked(int preset) {
    if (!skyeye_presets::IsValid(preset)) return ESP_ERR_INVALID_ARG;
    if (camera_ == nullptr) return ESP_ERR_INVALID_STATE;

    auto& cam_cfg = CameraConfig::GetInstance();
    cam_cfg.Load();
    const auto eff = skyeye_presets::Resolve(preset, cam_cfg.Get());

    // 先改分辨率再改画质：分辨率切换会重配 OV2640 窗口，画质随后写入生效
    esp_err_t rc = camera_->SetResolution(eff.resolution);
    if (!camera_->SetQuality(eff.quality) && rc == ESP_OK) rc = ESP_FAIL;
    uint32_t interval = static_cast<uint32_t>(camera_limits::FpsToIntervalMs(eff.fps));
    if (interval < 33) interval = 33;
    if (interval > 1000) interval = 1000;
    frame_interval_ms_.store(interval, std::memory_order_release);
    preset_.store(preset, std::memory_order_release);
    ESP_LOGI(TAG, "preset -> %d (%s): res=%s fps=%d quality=%d interval=%ums",
             preset, skyeye_presets::Key(preset),
             camera_limits::ResolutionName(eff.resolution), eff.fps, eff.quality,
             static_cast<unsigned>(interval));
    return rc;
}

esp_err_t SkyEyeStreamServer::SetQualityPreset(int preset) {
    if (!skyeye_presets::IsValid(preset)) return ESP_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lock(preset_mutex_);
    // 未运行时只保存偏好，下次 Start 按新档位初始化摄像头；运行中立即热切换
    if (running_.load(std::memory_order_acquire) && camera_ != nullptr) {
        esp_err_t rc = ApplyPresetLocked(preset);
        if (rc != ESP_OK) return rc;
    } else {
        preset_.store(preset, std::memory_order_release);
    }
    SavePreset(preset);
    return ESP_OK;
}

int SkyEyeStreamServer::GetEffectiveFps() const {
    if (!running_.load(std::memory_order_acquire)) return 0;
    // 无人观看时推流循环尚未启动（不抓帧），等效帧率为 0（自动降速到停采）
    if (client_count_.load(std::memory_order_acquire) == 0) return 0;
    const uint32_t interval = frame_interval_ms_.load(std::memory_order_acquire);
    return interval > 0 ? static_cast<int>(1000 / interval) : 0;
}

// ---------------------------------------------------------------------------
// 启动 / 停止
// ---------------------------------------------------------------------------
esp_err_t SkyEyeStreamServer::Start(Ov2640Camera* camera, uint16_t port,
                                    uint32_t frame_interval_ms) {
    if (running_.load(std::memory_order_acquire)) return ESP_OK;
    if (camera == nullptr) return ESP_ERR_INVALID_ARG;

    // 启动时序修复：先清理可能残留的旧 httpd 句柄，避免重复注册端口失败后留下半启动状态
    if (server_ != nullptr) {
        httpd_stop(server_);
        server_ = nullptr;
    }

    camera_ = camera;
    LoadSavedPreset();
    int preset = preset_.load(std::memory_order_acquire);
    if (!skyeye_presets::IsValid(preset)) preset = skyeye_presets::kDefaultPreset;

    // 先把清晰度档位应用到摄像头，再起 HTTP 服务；摄像头配置失败时不监听端口
    {
        std::lock_guard<std::mutex> lock(preset_mutex_);
        esp_err_t cfg_rc = ApplyPresetLocked(preset);
        if (cfg_rc != ESP_OK) {
            ESP_LOGW(TAG, "apply preset at start failed: 0x%x, fallback to camera config", cfg_rc);
            CameraConfig::GetInstance().ApplyToCurrent();
        }
    }
    // 帧间隔由清晰度档位决定（frame_interval_ms 参数为历史兼容保留，不再覆盖档位）
    (void)frame_interval_ms;

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = port;
    // 控制套接字端口需全局唯一（默认 32768 留给配网组件，32769 给后台）
    config.ctrl_port = ESP_HTTPD_DEF_CTRL_PORT + 2;
    config.max_uri_handlers = 5;
    config.stack_size = 8192;          // MJPEG 循环与字符串复制需要更大栈
    config.lru_purge_enable = true;    // 浏览器断开后尽快回收 socket

    httpd_handle_t server = nullptr;
    esp_err_t err = httpd_start(&server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed on port %u: 0x%x", port, err);
        camera_ = nullptr;
        return err;
    }

    httpd_uri_t uris[] = {
        { "/",         HTTP_GET,  HandleRoot,     nullptr },
        { "/stream",   HTTP_GET,  HandleStream,   nullptr },
        { "/snapshot", HTTP_GET,  HandleSnapshot, nullptr },
        { "/status",   HTTP_GET,  HandleStatus,   nullptr },
        { "/quality",  HTTP_GET,  HandleQuality,  nullptr },
    };
    for (auto& uri : uris) {
        err = httpd_register_uri_handler(server, &uri);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "register %s failed: 0x%x", uri.uri, err);
            httpd_stop(server);
            camera_ = nullptr;
            return err;
        }
    }
    // GET/POST 共用 /quality：httpd 同一 URI 允许注册不同 method
    httpd_uri_t quality_post = { "/quality", HTTP_POST, HandleQuality, nullptr };
    err = httpd_register_uri_handler(server, &quality_post);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "register POST /quality failed: 0x%x", err);
        httpd_stop(server);
        camera_ = nullptr;
        return err;
    }

    port_ = port;
    server_ = server;
    client_count_.store(0, std::memory_order_release);
    frames_sent_ = 0;
    stale_reclaims_ = 0;
    // running_ 最后置位：所有 handler 都依赖它判定服务是否可用
    running_.store(true, std::memory_order_release);

    // 复用 moss-admin.local 主机名，避免 ESP-IDF mDNS 单主机名限制。
    // 后台在 :8080，天眼在 :80，两者通过端口区分。
#if defined(CONFIG_ESP_550W_HAS_LEGACY_MDNS)
    err = mdns_init();
    if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
        mdns_hostname_set("moss-admin");
        mdns_instance_name_set("MOSS 550W SkyEye");
        err = mdns_service_add(nullptr, "_skyeye", "_tcp", port_, nullptr, 0);
        if (err == ESP_OK) {
            mdns_service_added_ = true;
        } else {
            ESP_LOGW(TAG, "mDNS service add failed: 0x%x", err);
        }
    } else {
        ESP_LOGW(TAG, "mDNS unavailable: 0x%x", err);
    }
#else
    ESP_LOGI(TAG, "mDNS disabled (IDF v6): use device IP directly");
#endif

    ESP_LOGI(TAG, "SkyEye MJPEG started: port=%u preset=%s interval=%ums",
             port_, skyeye_presets::Key(preset_),
             static_cast<unsigned>(frame_interval_ms_.load()));
    return ESP_OK;
}

void SkyEyeStreamServer::Stop() {
    if (!running_.exchange(false, std::memory_order_acq_rel)) return;

    // 先清 running_，让 HandleStream 尽快退出；httpd_stop 会关闭剩余 socket。
    if (server_ != nullptr) {
        httpd_stop(server_);
        server_ = nullptr;
    }
    if (mdns_service_added_) {
#if defined(CONFIG_ESP_550W_HAS_LEGACY_MDNS)
        mdns_service_remove("_skyeye", "_tcp");
#endif
        mdns_service_added_ = false;
    }
    // 推流结束恢复摄像头基础配置（分辨率 + 画质），避免识物图片糊/分辨率不对
    {
        std::lock_guard<std::mutex> lock(preset_mutex_);
        if (camera_ != nullptr) {
            CameraConfig::GetInstance().ApplyToCurrent();
        }
        camera_ = nullptr;
    }
    client_count_.store(0, std::memory_order_release);
    ESP_LOGI(TAG, "SkyEye MJPEG stopped");
}

std::string SkyEyeStreamServer::GetAccessUrl() const {
    esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (netif == nullptr) netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    if (netif != nullptr) {
        esp_netif_ip_info_t info{};
        if (esp_netif_get_ip_info(netif, &info) == ESP_OK && info.ip.addr != 0) {
            char url[48] = {};
            snprintf(url, sizeof(url), "http://" IPSTR "/", IP2STR(&info.ip));
            return std::string(url);
        }
    }
    return "http://moss-admin.local/";
}

std::string SkyEyeStreamServer::BuildStatusJson() const {
    const int preset = preset_.load(std::memory_order_acquire);
    const auto eff = skyeye_presets::Resolve(preset, CameraConfig::GetInstance().Get());
    const bool running = running_.load(std::memory_order_acquire);
    const size_t clients = client_count_.load(std::memory_order_acquire);
    const uint32_t interval = frame_interval_ms_.load(std::memory_order_acquire);
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "running", running);
    cJSON_AddNumberToObject(root, "clients", static_cast<double>(clients));
    cJSON_AddNumberToObject(root, "port", port_);
    cJSON_AddNumberToObject(root, "preset", preset);
    cJSON_AddStringToObject(root, "preset_key", skyeye_presets::Key(preset));
    cJSON_AddStringToObject(root, "preset_label", skyeye_presets::Label(preset));
    cJSON_AddStringToObject(root, "resolution", camera_limits::ResolutionName(eff.resolution));
    cJSON_AddNumberToObject(root, "width", camera_limits::ResolutionWidth(eff.resolution));
    cJSON_AddNumberToObject(root, "height", camera_limits::ResolutionHeight(eff.resolution));
    cJSON_AddNumberToObject(root, "fps", 1000 / (interval > 0 ? interval : 100));
    cJSON_AddNumberToObject(root, "frame_interval_ms", interval);
    cJSON_AddNumberToObject(root, "effective_fps", GetEffectiveFps());
    // 无人观看时推流循环自然停采（无抓帧、无带宽），前台据此提示「自动降速」
    cJSON_AddBoolToObject(root, "idle", clients == 0);
    char* text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    std::string out = text != nullptr ? text : "{\"ok\":false}";
    if (text != nullptr) cJSON_free(text);
    return out;
}

// ---------------------------------------------------------------------------
// HTTP handlers
// ---------------------------------------------------------------------------
esp_err_t SkyEyeStreamServer::HandleRoot(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, kViewerHtml);
}

esp_err_t SkyEyeStreamServer::HandleStream(httpd_req_t* req) {
    auto& self = GetInstance();
    if (!self.running_.load(std::memory_order_acquire) || self.camera_ == nullptr) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_send(req, "skyeye not running", HTTPD_RESP_USE_STRLEN);
    }

    // 限制为 2 个客户端：允许后台预览与独立直播页同时观看，
    // 同时避免过多连接同时抢占摄像头帧缓冲和 WiFi 带宽。
    const size_t previous = self.client_count_.fetch_add(1, std::memory_order_acq_rel);
    if (previous >= kMaxStreamClients) {
        self.client_count_.fetch_sub(1, std::memory_order_acq_rel);
        httpd_resp_set_hdr(req, "Retry-After", "3");
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_send(req, "too many stream clients", HTTPD_RESP_USE_STRLEN);
    }
    ClientGuard guard(self.client_count_);

    // 发送超时：客户端停止读取时不至于永久阻塞工作线程（lwIP 支持时生效）
    const int sock = httpd_req_to_sockfd(req);
    if (sock >= 0) {
        struct timeval tv;
        tv.tv_sec = kClientSendTimeoutMs / 1000;
        tv.tv_usec = 0;
        setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    }

    httpd_resp_set_type(req, "multipart/x-mixed-replace; boundary=mossframe");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store, no-cache, must-revalidate");
    httpd_resp_set_hdr(req, "Pragma", "no-cache");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");

    char part_header[160] = {};
    std::string jpeg;
    jpeg.reserve(48 * 1024);
    int64_t last_success_ms = esp_timer_get_time() / 1000;

    while (self.running_.load(std::memory_order_acquire)) {
        // 无效连接自动回收：对端已关闭 / 重置时立即退出，释放客户端名额与摄像头
        if (!IsSocketAlive(sock)) {
            self.stale_reclaims_++;
            ESP_LOGW(TAG, "stream client closed by peer, reaping");
            break;
        }
        // 僵死连接（不读不关、发送超时）连续超过阈值也回收
        if (esp_timer_get_time() / 1000 - last_success_ms > kClientSendTimeoutMs) {
            self.stale_reclaims_++;
            ESP_LOGW(TAG, "stream client stalled >%lldms, reaping",
                     static_cast<long long>(kClientSendTimeoutMs));
            break;
        }

        const auto frame_start = std::chrono::steady_clock::now();
        if (!self.camera_->GetJpegFrame(jpeg)) {
            ESP_LOGW(TAG, "capture failed, retrying");
            vTaskDelay(pdMS_TO_TICKS(250));
            continue;
        }

        const int header_len = snprintf(
            part_header, sizeof(part_header),
            "--%s\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n",
            kBoundary, static_cast<unsigned>(jpeg.size()));
        if (header_len <= 0 || static_cast<size_t>(header_len) >= sizeof(part_header)) {
            break;
        }

        esp_err_t err = httpd_resp_send(req, part_header, header_len);
        if (err == ESP_OK) err = httpd_resp_send(req, jpeg.data(), jpeg.size());
        if (err == ESP_OK) err = httpd_resp_send_chunk(req, "\r\n", 2);
        if (err != ESP_OK) {
            self.stale_reclaims_++;
            break;
        }
        last_success_ms = esp_timer_get_time() / 1000;
        self.frames_sent_++;

        // 使用当前档位的帧间隔（SetQualityPreset 可热更新），避免 VGA+ 占满网络。
        const uint32_t interval_ms = self.frame_interval_ms_.load(std::memory_order_acquire);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - frame_start).count();
        const int64_t delay_ms = static_cast<int64_t>(interval_ms) - elapsed;
        if (delay_ms > 0) {
            vTaskDelay(pdMS_TO_TICKS(delay_ms));
        } else {
            vTaskDelay(pdMS_TO_TICKS(1)); // 主动让出 CPU，保证 Stop() 能及时观察到状态
        }
    }

    ESP_LOGI(TAG, "stream client disconnected");
    return ESP_OK;
}

esp_err_t SkyEyeStreamServer::HandleSnapshot(httpd_req_t* req) {
    auto& self = GetInstance();
    if (!self.running_.load(std::memory_order_acquire) || self.camera_ == nullptr) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_send(req, "skyeye not running", HTTPD_RESP_USE_STRLEN);
    }

    std::string jpeg;
    if (!self.camera_->GetJpegFrame(jpeg)) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "capture failed");
    }

    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Content-Length", std::to_string(jpeg.size()).c_str());
    return httpd_resp_send(req, jpeg.data(), jpeg.size());
}

esp_err_t SkyEyeStreamServer::HandleStatus(httpd_req_t* req) {
    auto& self = GetInstance();
    const std::string body = self.BuildStatusJson();
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_sendstr(req, body.c_str());
}

// 五档清晰度：
//   GET  /quality           -> 当前档位与有效参数 JSON
//   POST /quality?preset=hd -> 切换（支持 fast/smooth/follow/hd/ultra 或 0..4）
esp_err_t SkyEyeStreamServer::HandleQuality(httpd_req_t* req) {
    auto& self = GetInstance();
    if (req->method == HTTP_POST) {
        char query[96] = {};
        char val[24] = {};
        std::string preset_str;
        if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
            httpd_query_key_value(query, "preset", val, sizeof(val)) == ESP_OK) {
            preset_str = val;
        } else {
            // 兼容 JSON body：{"preset":"hd"} 或 {"preset":3}
            char body[128] = {};
            int len = httpd_req_recv(req, body, sizeof(body) - 1);
            if (len > 0) {
                body[len] = '\0';
                cJSON* root = cJSON_Parse(body);
                if (root != nullptr) {
                    cJSON* item = cJSON_GetObjectItemCaseSensitive(root, "preset");
                    if (cJSON_IsString(item) && item->valuestring != nullptr) {
                        preset_str = item->valuestring;
                    } else if (cJSON_IsNumber(item)) {
                        preset_str = std::to_string(item->valueint);
                    }
                    cJSON_Delete(root);
                }
            }
        }
        int preset = -1;
        if (preset_str.empty() || !skyeye_presets::Parse(preset_str, preset)) {
            httpd_resp_set_status(req, "400 Bad Request");
            httpd_resp_set_type(req, "application/json");
            return httpd_resp_sendstr(req,
                "{\"ok\":false,\"error\":\"invalid preset (fast/smooth/follow/hd/ultra or 0..4)\"}");
        }
        esp_err_t rc = self.SetQualityPreset(preset);
        if (rc != ESP_OK) {
            httpd_resp_set_status(req, "500 Internal Server Error");
            httpd_resp_set_type(req, "application/json");
            return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"apply preset failed\"}");
        }
    }
    const std::string body = self.BuildStatusJson();
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_sendstr(req, body.c_str());
}
