// ============================================================================
// 文件：skyeye_stream.cc
// 模块：天眼 MJPEG 推流服务实现
// 职责：启动独立 HTTP 服务，循环抓取 OV2640 JPEG 帧并写入 multipart/x-mixed-replace 响应，同时提供快照、状态与观看页。
// 依据：MJPEG over HTTP 标准边界帧格式；反编译中的 MossStreamServer、moss-cam 服务与天眼红灯联动语义。
// 依赖：skyeye_stream.h、esp_http_server.h、mdns.h、esp_netif.h、freertos/FreeRTOS.h、freertos/task.h。
// 注意：客户端断开或 Stop() 后必须立即退出循环；每个 fb 复制后立即归还；只允许 1 个流客户端，防止帧缓冲和带宽耗尽。
// ============================================================================
#include "skyeye_stream.h"
#include "config.h"
#include "camera_config.h"

#include <esp_log.h>
#include <esp_netif.h>
// ESP-IDF v6 已移除独立 mdns 组件：默认关闭，用 IP 访问；定义 CONFIG_ESP_550W_HAS_LEGACY_MDNS=1 可启用
#if defined(CONFIG_ESP_550W_HAS_LEGACY_MDNS)
#include <mdns.h>
#endif
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <chrono>
#include <cstdio>
#include <cstring>

#define TAG "SkyEyeStream"

namespace {

// MJPEG 边界串。浏览器根据该边界拆分每一张 JPEG。
constexpr const char* kBoundary = "mossframe";

// 简易观看页只依赖设备本身，不加载任何外部 CDN 资源。
constexpr const char* kViewerHtml = R"MOSS_VIEWER(<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>MOSS 550W · 天眼</title>
<style>
:root{color-scheme:dark}body{margin:0;background:#08090b;color:#f5f5f7;font:14px -apple-system,BlinkMacSystemFont,"PingFang SC","Microsoft YaHei",sans-serif}
header{display:flex;align-items:center;gap:12px;padding:14px 18px;border-bottom:1px solid #222}header h1{font-size:16px;margin:0}
main{max-width:960px;margin:22px auto;padding:0 14px}img{width:100%;background:#000;border-radius:14px;display:block}
.tip{color:#8e8e93;margin-top:12px;line-height:1.6}a{color:#0a84ff}
</style>
</head>
<body>
<header><h1>MOSS 550W · 天眼实时画面</h1></header>
<main>
<img id="video" src="/stream" alt="MJPEG stream">
<div class="tip" id="tip">正在连接视频流…</div>
<div class="tip"><a href="/snapshot" target="_blank">打开当前快照</a> · <a href="/status" target="_blank">查看状态 JSON</a></div>
</main>
<script>
const img=document.getElementById('video'),tip=document.getElementById('tip');
img.onload=()=>tip.textContent='视频流已连接';
img.onerror=()=>{tip.textContent='视频流已断开，3 秒后重连';setTimeout(()=>{img.src='/stream?t='+Date.now()},3000)};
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

} // namespace

SkyEyeStreamServer& SkyEyeStreamServer::GetInstance() {
    static SkyEyeStreamServer instance;
    return instance;
}

esp_err_t SkyEyeStreamServer::Start(Ov2640Camera* camera, uint16_t port,
                                    uint32_t frame_interval_ms) {
    if (running_.load(std::memory_order_acquire)) return ESP_OK;
    if (camera == nullptr) return ESP_ERR_INVALID_ARG;

    // 限制到 5~30fps，避免过高频率耗尽 CPU / PSRAM，也避免过低频率导致浏览器频繁重连。
    if (frame_interval_ms < 33) frame_interval_ms = 33;
    if (frame_interval_ms > 1000) frame_interval_ms = 1000;

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = port;
    // 控制套接字端口需全局唯一（默认 32768 留给配网组件，32769 给后台）
    config.ctrl_port = ESP_HTTPD_DEF_CTRL_PORT + 2;
    config.max_uri_handlers = 4;
    config.stack_size = 8192;          // MJPEG 循环与字符串复制需要更大栈
    config.lru_purge_enable = true;    // 浏览器断开后尽快回收 socket

    httpd_handle_t server = nullptr;
    esp_err_t err = httpd_start(&server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed on port %u: 0x%x", port, err);
        return err;
    }

    httpd_uri_t uris[] = {
        { "/",         HTTP_GET, HandleRoot,     nullptr },
        { "/stream",   HTTP_GET, HandleStream,   nullptr },
        { "/snapshot", HTTP_GET, HandleSnapshot, nullptr },
        { "/status",   HTTP_GET, HandleStatus,   nullptr },
    };
    for (auto& uri : uris) {
        err = httpd_register_uri_handler(server, &uri);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "register %s failed: 0x%x", uri.uri, err);
            httpd_stop(server);
            return err;
        }
    }

    camera_ = camera;
    port_ = port;
    frame_interval_ms_ = frame_interval_ms;
    // 推流画质与帧率取自 CameraConfig（可在 Web 后台/MCP 配置）；
    // 停止时恢复识物用的基准质量 CAM_JPEG_QUALITY。
    CameraConfig::GetInstance().Load();
    const auto cam_cfg = CameraConfig::GetInstance().Get();
    camera_->SetQuality(cam_cfg.quality);
    frame_interval_ms_ = static_cast<uint32_t>(camera_limits::FpsToIntervalMs(cam_cfg.fps));
    server_ = server;
    client_count_.store(0, std::memory_order_release);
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

    ESP_LOGI(TAG, "SkyEye MJPEG started: port=%u interval=%ums",
             port_, static_cast<unsigned>(frame_interval_ms_));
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
    // 推流结束恢复识物/快照用的高质量档位，避免识物图片糊
    if (camera_ != nullptr) {
        camera_->SetQuality(CAM_JPEG_QUALITY);
    }
    camera_ = nullptr;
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
        return httpd_resp_send(req,
                                    "too many stream clients", HTTPD_RESP_USE_STRLEN);
    }
    ClientGuard guard(self.client_count_);

    httpd_resp_set_type(req, "multipart/x-mixed-replace; boundary=mossframe");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store, no-cache, must-revalidate");
    httpd_resp_set_hdr(req, "Pragma", "no-cache");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");

    char part_header[160] = {};
    std::string jpeg;
    jpeg.reserve(48 * 1024);

    while (self.running_.load(std::memory_order_acquire)) {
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
        if (err != ESP_OK) break;
        err = httpd_resp_send(req, jpeg.data(), jpeg.size());
        if (err != ESP_OK) break;
        err = httpd_resp_send_chunk(req, "\r\n", 2);
        if (err != ESP_OK) break;

        // 使用固定最小帧间隔，避免 VGA JPEG 以最大速度发送占满网络。
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - frame_start).count();
        const int64_t delay_ms = static_cast<int64_t>(self.frame_interval_ms_) - elapsed;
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
    char body[192] = {};
    snprintf(body, sizeof(body),
             "{\"ok\":true,\"running\":%s,\"clients\":%u,\"port\":%u}",
             self.IsRunning() ? "true" : "false",
             static_cast<unsigned>(self.GetClientCount()),
             static_cast<unsigned>(self.GetPort()));

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_sendstr(req, body);
}
