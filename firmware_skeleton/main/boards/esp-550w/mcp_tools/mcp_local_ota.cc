// ============================================================================
// 文件：mcp_tools/mcp_local_ota.cc
// 模块：本地 OTA MCP 工具（2 个）
// 职责：注册 self.LocalOTA.start/stop；start 需二次确认，开启时关闭天眼避免端口冲突；
//       真正启动独立 esp_http_server 托管精简 OTA 上传页，注册 POST /upload（esp_ota 写入）、
//       GET /Now（当前固件信息 JSON）、GET /status（OTA 运行状态）。
// 依据：反编译 FUN_4201b954 与日志 "需要再次询问是否'确认'开启本地OTA服务"；
//       mDNS moss-ota.local；V2.0 更新日志的本地 OTA + 固件回滚能力。
// 依赖：esp_http_server.h、esp_ota.h、esp_ota_ops.h、esp_partition.h、
//       esp_system.h、mdns.h、esp_netif.h、cJSON.h、mcp_server.h、mcp_skyeye.h。
// ============================================================================
#include "mcp_local_ota.h"
#include "mcp_server.h"
#include "mcp_skyeye.h"
#include "../config.h"   // 统一版本定义 FW_VERSION / ESP550W_HW_VERSION

#include <esp_log.h>
#include <esp_http_server.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <esp_netif.h>
// ESP-IDF v6 已移除独立 mdns 组件：默认关闭，用 IP 访问；定义 CONFIG_ESP_550W_HAS_LEGACY_MDNS=1 可启用
#if defined(CONFIG_ESP_550W_HAS_LEGACY_MDNS)
#include <mdns.h>
#endif
#include <cJSON.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>

#define TAG "McpLocalOta"

// V2.1 激活看门狗：受限模式下拒绝所有非激活 MCP 工具调用
extern "C" bool IsRestrictedMode();
extern "C" const char* GetRestrictedReason();
#define CHECK_RESTRICTED() if (IsRestrictedMode()) return std::string(GetRestrictedReason());

namespace {

// 当前固件元数据（编译时自动注入，若无则为占位值）
#ifndef FW_PROJECT_NAME
#define FW_PROJECT_NAME "MOSS-550W"
#endif
#ifndef FW_VERSION
#define FW_VERSION "2.1"
#endif
#ifndef FW_DATE
#define FW_DATE __DATE__
#endif
#ifndef FW_TIME
#define FW_TIME __TIME__
#endif

// ---------------------------------------------------------------------------
// 精简 OTA 上传页：单文件选择 + 进度条 + 自动重启
// 不依赖任何外部 CDN，保证 ESP32 内嵌即可运行。
// ---------------------------------------------------------------------------
constexpr const char* kOtaHtml = R"OTA_HTML(<!DOCTYPE html>
<html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>MOSS 550W · 本地 OTA</title>
<style>
:root{color-scheme:dark}*{box-sizing:border-box}
body{margin:0;background:#0a0f1a;color:#e2e8f0;font:14px -apple-system,"PingFang SC","Microsoft YaHei",sans-serif;min-height:100vh;display:grid;place-items:center;padding:24px}
.box{background:#111827;border:1px solid rgba(0,200,255,.2);border-radius:16px;padding:28px;max-width:420px;width:100%;box-shadow:0 8px 32px rgba(0,0,0,.3)}
h1{font-size:20px;margin:0 0 4px;color:#00c8ff}
.sub{color:#94a3b8;font-size:12px;margin-bottom:20px}
.info{background:rgba(0,200,255,.08);border:1px solid rgba(0,200,255,.15);border-radius:10px;padding:14px;margin-bottom:16px;font-size:12px;line-height:1.6}
.info p{margin:4px 0}
.drop{border:2px dashed rgba(0,200,255,.4);border-radius:12px;padding:28px;text-align:center;cursor:pointer;transition:.2s;margin-bottom:14px}
.drop:hover,.drop.active{border-color:#00c8ff;background:rgba(0,200,255,.05)}
#file{display:none}
.btn{display:block;width:100%;padding:12px;border:0;border-radius:10px;background:#00c8ff;color:#0a0f1a;font-weight:600;font-size:14px;cursor:pointer;transition:.15s}
.btn:disabled{background:#374151;color:#9ca3af;cursor:not-allowed}
.btn.danger{background:#ff4d6a;color:#fff}
.bar{height:10px;background:#1f2937;border-radius:5px;overflow:hidden;margin-top:14px}
.bar>i{display:block;height:100%;background:linear-gradient(90deg,#00c8ff,#00ffaa);width:0;transition:width .3s}
.msg{margin-top:14px;padding:10px;border-radius:8px;font-size:12px;display:none}
.msg.ok{background:rgba(0,255,170,.1);color:#00ffaa;display:block}
.msg.err{background:rgba(255,77,106,.1);color:#ff4d6a;display:block}
</style></head>
<body><div class="box">
<h1>MOSS 550W · 本地 OTA</h1>
<div class="sub">上传 .bin 固件进行本地升级（HTTP 明文，仅局域网）</div>
<div class="info" id="fwInfo">加载当前固件信息…</div>
<label class="drop" for="file" id="drop">📦 点击或拖拽选择固件 .bin 文件<input type="file" id="file" accept=".bin"></label>
<button class="btn" id="up" disabled>上传更新</button>
<div class="bar"><i id="prg"></i></div>
<div class="msg" id="msg"></div>
</div>
<script>
const $=id=>document.getElementById(id);
let file=null;
const drop=$('drop'),f=$('file');
['dragover','dragenter'].forEach(e=>drop.addEventListener(e,ev=>{ev.preventDefault();drop.classList.add('active')}));
['dragleave','dragend','drop'].forEach(e=>drop.addEventListener(e,ev=>{ev.preventDefault();drop.classList.remove('active')}));
drop.addEventListener('drop',ev=>{file=ev.dataTransfer.files[0];drop.textContent='📦 '+file.name+' ('+(file.size/1024/1024).toFixed(2)+' MB)';$('up').disabled=false});
f.addEventListener('change',()=>{file=f.files[0];drop.textContent='📦 '+file.name+' ('+(file.size/1024/1024).toFixed(2)+' MB)';$('up').disabled=false});
fetch('/Now').then(r=>r.json()).then(d=>{
  $('fwInfo').innerHTML=`<p>当前分区: <b>${d.ota_slot||'?'}</b> · 偏移 0x${(d.address||0).toString(16)}</p>`+
    `<p>固件名称: <b>${d.project_name||'?'}</b>　版本: <b>${d.version||'?'}</b></p>`+
    `<p>编译时间: ${d.date||'?'} ${d.time||'?'}</p>`;
}).catch(()=>$('fwInfo').innerHTML='<p style="color:#ff4d6a">⚠ 无法读取固件信息，请确认设备正常运行</p>');
$('up').onclick=()=>{
  if(!file)return;
  $('up').disabled=true;const x=new XMLHttpRequest();
  x.open('POST','/upload',true);
  x.upload.onprogress=e=>{if(e.lengthComputable){const p=Math.round(e.loaded/e.total*100);$('prg').style.width=p+'%';}};
  x.onload=()=>{try{const d=JSON.parse(x.responseText);if(x.status===200){show('✅ '+d.message+'　等待设备重启…','ok');poke();}else show('❌ 上传失败 ('+x.status+')','err');}catch(e){show('❌ 解析响应失败','err');}$('up').disabled=false;};
  x.onerror=()=>show('❌ 网络错误','err');
  x.send(file);
};
function show(m,t){$('msg').textContent=m;$('msg').className='msg '+t}
function poke(){const iv=setInterval(()=>{fetch('/status').then(r=>{if(r.ok)return;clearInterval(iv);show('🔄 设备已重启，页面即将刷新…','ok');setTimeout(()=>location.reload(true),2000);}).catch(()=>{clearInterval(iv);show('🔄 设备已重启…','ok');setTimeout(()=>location.reload(true),2000);})},1500);}
</script></body></html>)OTA_HTML";

// OTA 运行时状态
struct OtaCtx {
    httpd_handle_t server = nullptr;    // HTTP 服务句柄
    bool running = false;               // 服务是否启动
    bool mdns_added = false;            // mDNS 服务是否注册成功
    esp_ota_handle_t ota_handle = 0;  // 当前 OTA 写入句柄（0=空闲；IDF v6 起为 uint32_t）
    bool ota_active = false;            // 是否正在执行 OTA 写入
    size_t ota_total = 0;               // 当前 OTA 固件总大小（字节）
    size_t ota_written = 0;             // 已写入字节数
    std::string ota_slot_name;          // 目标 OTA 分区名（ota_0 / ota_1）
};

OtaCtx g_ctx;

// ---------------------------------------------------------------------------
// 工具：统一 JSON 响应（复用 admin_server 模式）
// ---------------------------------------------------------------------------
esp_err_t SendJsonOta(httpd_req_t* req, cJSON* root) {
    char* text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (text == nullptr) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "json alloc failed");
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(req, text);
    free(text);
    return err;
}

std::string LocalIpStr() {
    esp_netif_t* n = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!n) n = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    if (!n) return "0.0.0.0";
    esp_netif_ip_info_t i;
    if (esp_netif_get_ip_info(n, &i) != ESP_OK) return "0.0.0.0";
    char b[16]; snprintf(b, sizeof(b), IPSTR, IP2STR(&i.ip));
    return std::string(b);
}

// ---------------------------------------------------------------------------
// GET / —— 精简 OTA 上传页
// ---------------------------------------------------------------------------
esp_err_t HandleOtaRoot(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, kOtaHtml);
}

// ---------------------------------------------------------------------------
// GET /Now —— 当前固件信息（原厂页面 onload 自动 fetch 此路由）
// ---------------------------------------------------------------------------
esp_err_t HandleNow(httpd_req_t* req) {
    const esp_partition_t* running = esp_ota_get_running_partition();
    // IDF v6: esp_ota_get_state_partition 需 2 参且返回状态，此处用「下一个可写分区」
    const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);

    cJSON* root = cJSON_CreateObject();
    if (running) {
        cJSON_AddNumberToObject(root, "address", running->address);
        // offset 显示为 0xHEX，保持整型即可
        const char* slot_name = (running->label[0]) ? running->label : "unknown";
        cJSON_AddStringToObject(root, "ota_slot", slot_name);
    } else {
        cJSON_AddNumberToObject(root, "address", 0);
        cJSON_AddStringToObject(root, "ota_slot", "unknown");
    }
    // 目标分区（下一个要刷的）：OTA 分区对（ota_0 / ota_1）交替
    if (target) {
        const char* t = (target->label[0]) ? target->label : "ota_next";
        // 同时告诉用户"下一个要刷到哪个分区"
        cJSON_AddStringToObject(root, "next_slot", t);
    }
    cJSON_AddStringToObject(root, "project_name", FW_PROJECT_NAME);
    cJSON_AddStringToObject(root, "version", FW_VERSION);
    cJSON_AddStringToObject(root, "date", FW_DATE);
    cJSON_AddStringToObject(root, "time", FW_TIME);
    return SendJsonOta(req, root);
}

// ---------------------------------------------------------------------------
// GET /status —— OTA 服务运行状态（前端轮询重启用）
// ---------------------------------------------------------------------------
esp_err_t HandleOtaStatus(httpd_req_t* req) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "running", g_ctx.running);
    cJSON_AddBoolToObject(root, "ota_active", g_ctx.ota_active);
    cJSON_AddStringToObject(root, "ip", LocalIpStr().c_str());
    return SendJsonOta(req, root);
}

// ---------------------------------------------------------------------------
// POST /upload —— 固件上传 + esp_ota 写入 + 自动重启
// 流程：
//   1. esp_ota_get_next_update_partition() → 拿到 OTA 分区对里没跑的那个
//   2. esp_ota_begin(partition, OTA_SIZE_UNKNOWN, &handle) 开始写入
//   3. 循环 httpd_req_recv() 收数据，每次 esp_ota_write(handle, chunk, len)
//   4. esp_ota_end(handle) 完成（校验 + 标记下一次启动分区）
//   5. esp_restart() 重启生效
// 注意：Content-Length 从请求头读；若客户端未发送则每次 recv 4KB 循环到断。
//       HTTP POST Body 上限由 httpd 配置的 recv_wait_timeout 和 chunk 大小共同决定，
//       大文件分块上传，不能一次性 load 到堆上。
// ---------------------------------------------------------------------------
esp_err_t HandleUpload(httpd_req_t* req) {
    if (g_ctx.ota_active) {
        httpd_resp_set_status(req, "409 Conflict");
        return httpd_resp_send(req, "OTA already in progress", HTTPD_RESP_USE_STRLEN);
    }

    esp_err_t rc = ESP_OK;
    int content_len = req->content_len;  // HTTPD_DEFAULT_CONFIG 已默认带 Content-Length 解析

    if (content_len <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing Content-Length");
    }

    ESP_LOGI(TAG, "OTA upload start: content_len=%d", content_len);

    // 1. 确定目标分区
    const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);
    if (!target) {
        ESP_LOGE(TAG, "no next OTA partition found");
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_send(req, "no OTA partition", HTTPD_RESP_USE_STRLEN);
    }
    ESP_LOGI(TAG, "target partition: %s @ 0x%lx, size 0x%lx",
             target->label[0] ? target->label : "?",
             (unsigned long)target->address,
             (unsigned long)target->size);

    // 2. 开始 OTA 写入
    g_ctx.ota_active = true;
    g_ctx.ota_total = static_cast<size_t>(content_len);
    g_ctx.ota_written = 0;
    g_ctx.ota_slot_name = target->label[0] ? target->label : std::string("?");

    rc = esp_ota_begin(target, OTA_SIZE_UNKNOWN, &g_ctx.ota_handle);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_begin failed: 0x%x", rc);
        g_ctx.ota_active = false;
        g_ctx.ota_handle = 0;
        g_ctx.ota_total = 0; g_ctx.ota_written = 0;
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "ota begin failed");
    }

    // 3. 分块接收 + 写入
    constexpr size_t kChunk = 4096;
    std::vector<uint8_t> buf(kChunk);
    int remaining = content_len;
    while (remaining > 0) {
        int want = std::min(static_cast<int>(kChunk), remaining);
        int got = httpd_req_recv(req, reinterpret_cast<char*>(buf.data()), want);
        if (got <= 0) {
            ESP_LOGE(TAG, "recv failed: %d (expected %d more)", got, remaining);
            // 中断写入，回滚 OTA
            esp_ota_abort(g_ctx.ota_handle);
            g_ctx.ota_handle = 0;
            g_ctx.ota_active = false;
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "connection lost mid-upload");
        }
        rc = esp_ota_write(g_ctx.ota_handle, buf.data(), got);
        if (rc != ESP_OK) {
            ESP_LOGE(TAG, "esp_ota_write failed: 0x%x", rc);
            esp_ota_abort(g_ctx.ota_handle);
            g_ctx.ota_handle = 0;
            g_ctx.ota_active = false;
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "ota write failed");
        }
        remaining -= got;
        g_ctx.ota_written += got;
        if ((g_ctx.ota_written & 0xFFFF) == 0) {
            ESP_LOGI(TAG, "ota progress: %zu / %zu (%.1f%%)",
                     g_ctx.ota_written, g_ctx.ota_total,
                     100.0 * g_ctx.ota_written / g_ctx.ota_total);
        }
    }

    // 4. 完成 OTA：写引导标记
    rc = esp_ota_end(g_ctx.ota_handle);
    g_ctx.ota_handle = 0;
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_end failed: 0x%x", rc);
        g_ctx.ota_active = false;
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "ota end failed: checksum mismatch?");
    }

    ESP_LOGI(TAG, "OTA complete: wrote %zu bytes to %s, restarting in 1s...",
             g_ctx.ota_written, g_ctx.ota_slot_name.c_str());
    g_ctx.ota_active = false;

    // 5. 回 JSON 成功响应 → 1 秒后重启（让 HTTP 响应先发出去）
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "message", "OTA 升级成功，即将自动重启");
    cJSON_AddStringToObject(root, "ota_slot", g_ctx.ota_slot_name.c_str());
    cJSON_AddNumberToObject(root, "address", target->address);
    cJSON_AddStringToObject(root, "project_name", FW_PROJECT_NAME);
    cJSON_AddStringToObject(root, "version", FW_VERSION);
    cJSON_AddStringToObject(root, "date", FW_DATE);
    cJSON_AddStringToObject(root, "time", FW_TIME);
    esp_err_t send_rc = SendJsonOta(req, root);

    // 重启（延 1s，确保 HTTP 响应写完）
    xTaskCreate([](void*) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_restart();
    }, "ota_restart", 2048, nullptr, 10, nullptr);

    return send_rc;
}

// ---- URI 注册表 ----
httpd_uri_t kOtaUris[] = {
    { "/",       HTTP_GET,   HandleOtaRoot, nullptr },
    { "/Now",    HTTP_GET,   HandleNow,     nullptr },
    { "/upload", HTTP_POST,  HandleUpload,  nullptr },
    { "/status", HTTP_GET,   HandleOtaStatus, nullptr },
};

// ---------------------------------------------------------------------------
// OTA HTTP server 启停（内部实现，供 start/stop MCP 工具调用）
// 端口策略：先试 80（原厂 mDNS: moss-ota.local），失败回退到 8080。
// ---------------------------------------------------------------------------
esp_err_t OtaServerStart() {
    if (g_ctx.running) return ESP_OK;

    // 启动前确保天眼已停（两者抢 80 端口 + OV2640 摄像头资源）
    if (IsSkyEyeRunning()) {
        SetSkyEyeRunning(false);
        ESP_LOGI(TAG, "SkyEye stopped to free port 80 for OTA");
    }

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = 80;
    cfg.max_uri_handlers = 8;          // 4 条 URI + 预留
    cfg.stack_size = 6144;              // esp_ota_write 在回调内执行，栈要够
    cfg.recv_wait_timeout = 30;         // 上传大文件时延长等待（秒）
    cfg.lru_purge_enable = true;

    esp_err_t err = httpd_start(&g_ctx.server, &cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "port 80 busy (0x%x), retrying port 8080", err);
        cfg.server_port = 8080;
        err = httpd_start(&g_ctx.server, &cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "httpd_start failed on 8080 too: 0x%x", err);
            g_ctx.server = nullptr;
            return err;
        }
    }

    for (auto& uri : kOtaUris) {
        err = httpd_register_uri_handler(g_ctx.server, &uri);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "register %s failed: 0x%x", uri.uri, err);
            httpd_stop(g_ctx.server);
            g_ctx.server = nullptr;
            return err;
        }
    }

    // mDNS: moss-ota.local
#if defined(CONFIG_ESP_550W_HAS_LEGACY_MDNS)
    err = mdns_init();
    if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
        mdns_hostname_set("moss-ota");
        mdns_instance_name_set("MOSS 550W Local OTA");
        mdns_service_add(nullptr, "_http", "_tcp", cfg.server_port, nullptr, 0);
        g_ctx.mdns_added = true;
        ESP_LOGI(TAG, "OTA mDNS at http://moss-ota.local (port %u)", cfg.server_port);
    } else {
        ESP_LOGW(TAG, "mDNS init failed: 0x%x; use IP directly %s",
                 err, LocalIpStr().c_str());
    }
#else
    (void)LocalIpStr();
    ESP_LOGI(TAG, "mDNS disabled (IDF v6): use device IP directly");
#endif

    g_ctx.running = true;
    ESP_LOGI(TAG, "OTA server started on port %u", cfg.server_port);
    return ESP_OK;
}

void OtaServerStop() {
    if (!g_ctx.running) return;

    // 若 OTA 正在上传，先 abort 避免分区写一半断电后下次无法启动
    if (g_ctx.ota_active && g_ctx.ota_handle) {
        ESP_LOGW(TAG, "aborting in-progress OTA write");
        esp_ota_abort(g_ctx.ota_handle);
        g_ctx.ota_handle = 0;
        g_ctx.ota_active = false;
    }

    if (g_ctx.server != nullptr) {
        httpd_stop(g_ctx.server);
        g_ctx.server = nullptr;
    }
    if (g_ctx.mdns_added) {
#if defined(CONFIG_ESP_550W_HAS_LEGACY_MDNS)
        mdns_service_remove("_http", "_tcp");
#endif
        g_ctx.mdns_added = false;
    }

    g_ctx.running = false;
    ESP_LOGI(TAG, "OTA server stopped");
}

}  // namespace

// ============================================================================
// MCP 工具注册
// ============================================================================
static bool g_local_ota_running = false;  // 与 g_ctx.running 同步，供 MCP 工具查询

void RegisterLocalOtaTools() {
    auto& mcp = McpServer::GetInstance();

    // 1. LocalOTA.start —— 需二次确认才真正开启
    mcp.AddTool("self.LocalOTA.start",
        "开启本地OTA升级服务。开启后可在浏览器打开 http://moss-ota.local 上传固件，"
        "需要用户明确确认后才能开启，开启会暂时关闭天眼服务",
        PropertyList({
            Property("confirm", kPropertyTypeString, std::string("")),
        }),
        [](const PropertyList& p) -> ToolResult {
            CHECK_RESTRICTED()
            std::string confirm = p["confirm"].value<std::string>();
            // 二次确认：必须再次明确"确认"，防止 AI 误触导致服务异常
            if (confirm != "确认") {
                return std::string("需要再次询问是否'确认'开启本地OTA服务");
            }
            if (g_ctx.running || g_local_ota_running) {
                return std::string("本地OTA服务已在运行");
            }
            esp_err_t err = OtaServerStart();
            if (err != ESP_OK) {
                char buf[128];
                snprintf(buf, sizeof(buf), "OTA 服务启动失败 (0x%x)：端口可能被配网 portal 占用", err);
                return std::string(buf);
            }
            g_local_ota_running = true;
            return std::string("本地OTA服务已启动，请在浏览器打开 http://moss-ota.local 或 http://") +
                   LocalIpStr() +
                   "（若 80 端口被占用会 fallback 到 8080）";
        });

    // 2. LocalOTA.stop —— 关闭 OTA 服务
    mcp.AddTool("self.LocalOTA.stop",
        "关闭本地OTA升级服务",
        PropertyList(),
        [](const PropertyList&) -> ToolResult {
            CHECK_RESTRICTED()
            if (!g_ctx.running && !g_local_ota_running) {
                return std::string("本地OTA服务未在运行");
            }
            OtaServerStop();
            g_local_ota_running = false;
            return std::string("本地OTA服务已关闭");
        });

    ESP_LOGI("McpLocalOta", "本地OTA 2 个工具已注册");
}
