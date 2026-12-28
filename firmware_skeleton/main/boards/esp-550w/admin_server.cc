// ============================================================================
// 文件：admin_server.cc
// 模块：设备端后台 HTTP 服务器与 REST API 实现
// 职责：用 esp_http_server 托管内嵌管理页并注册 30+ 条 REST 路由，用 cJSON 解析/构造报文，lwIP 读取本机 IP，mdns 注册 _http._tcp:8080。
// 依据：从固件提取的 3 个内嵌网页（page1_0x354d2.html 等）证明原厂 :80 已被占用；状态字段取自 Application::GetDeviceState()/IsVoiceDetected() 等框架真实 API。
// 依赖：admin_page.h（生成物）、application.h、power_manager.h、stepper_motor.h、ws2812_led.h、mcp_tools/mcp_skyeye.h、esp_netif.h、esp_system.h、nvs.h。
// 注意：POST body 上限 1KB 防堆压力；httpd_uri_t 只初始化前 4 字段以兼容不同 IDF 版本；重启走 Application::Schedule 延迟执行，确保 HTTP 响应先发出。
// ============================================================================
#include "admin_server.h"
#include "admin_page.h"
#include "admin_auth.h"
#include "action_guard.h"
#include "board_info.h"
#include "camera_config.h"
#include "camera_limits.h"
#include "config.h"
#include "application.h"
#include "power_manager.h"
#include "stepper_motor.h"
#include "wake_word_config.h"
#include "person_track.h"
#include "ws2812_led.h"
#include "time_sync.h"
#include "moss_mqtt.h"
#include "moss_oled_display.h"
#include "net_config_logic.h"
#include "mcp_tools/mcp_skyeye.h"
#include "mcp_tools/mcp_local_ota.h"
#include "ota_logic.h"
#include "mcp_log.h"
#include "runtime_log.h"     // 运行日志环形缓冲（捕获 esp_log，供后台"日志查看"面板）
#include "skyeye_stream.h"
#include "skyeye_presets.h"
#include "device_switches.h"
#include "face_follow.h"
#include "face_follow_logic.h"

#include <lwip/sockets.h>         // getpeername / inet_ntop：读取来源 IP

#include <esp_log.h>
#include <esp_err.h>
#include <esp_http_server.h>
#include <esp_netif.h>
#include <esp_system.h>
#include <esp_chip_info.h>        // 芯片型号 / 核数 / Flash / PSRAM 能力位
#include <esp_idf_version.h>      // ESP-IDF 版本字符串
#include <esp_heap_caps.h>        // 内部 / PSRAM 堆剩余量
#include <esp_wifi.h>             // WiFi RSSI 信号强度
#include <esp_http_client.h>
#include <esp_ota_ops.h>
#include <esp_app_format.h>
#include <nvs.h>                  // 恢复出厂：按白名单擦除配置命名空间
#include <freertos/FreeRTOS.h>    // xTaskGetTickCount：运行时间 uptime
// ESP-IDF v6 已移除独立 mdns 组件（仅剩 lwIP 内置 mdns，API 不兼容）。
// 默认不启用 mDNS，管理后台通过设备 IP 访问；若你的环境仍有旧 mdns 组件，
// 可在 sdkconfig 或编译选项定义 CONFIG_ESP_550W_HAS_LEGACY_MDNS=1 重新启用。
#if defined(CONFIG_ESP_550W_HAS_LEGACY_MDNS)
#include <mdns.h>
#endif
#include <cJSON.h>

#include <cstring>
#include <cstdlib>
#include <cstdio>       // snprintf
#include <inttypes.h>   // PRIu32 等可移植整数格式宏
#include <string>
#include <atomic>
#include <algorithm>
#include <memory>
#include <mutex>
#include <new>
#include <vector>

#define TAG "AdminServer"

namespace {

// ---- 工具：统一 JSON 响应 ----
esp_err_t SendJson(httpd_req_t* req, cJSON* root) {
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

cJSON* MakeOk(const char* message = "ok") {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "message", message);
    return root;
}

esp_err_t SendError(httpd_req_t* req, const char* message) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", false);
    cJSON_AddStringToObject(root, "message", message);
    return SendJson(req, root);
}

// ---- 工具：读取 POST body 并解析为 JSON（上限 1KB，避免堆压力）----
cJSON* ReadJsonBody(httpd_req_t* req) {
    char buf[1024];
    if (req->content_len <= 0 || req->content_len >= static_cast<int>(sizeof(buf))) return nullptr;
    int received = 0;
    while (received < req->content_len) {
        int n = httpd_req_recv(req, buf + received, req->content_len - received);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) return nullptr;
        received += n;
    }
    buf[received] = '\0';
    return cJSON_Parse(buf);
}

const char* GetJsonString(cJSON* root, const char* key, const char* fallback = "") {
    cJSON* item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (cJSON_IsString(item) && item->valuestring != nullptr) return item->valuestring;
    return fallback;
}

int GetJsonInt(cJSON* root, const char* key, int fallback = 0) {
    cJSON* item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (cJSON_IsNumber(item)) return item->valueint;
    return fallback;
}

// ---- 工具：解析 "#RRGGBB" 或十进制数字，返回 0xRRGGBB ----
uint32_t ParseColor(cJSON* root, const char* key, uint32_t fallback) {
    cJSON* item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (cJSON_IsString(item) && item->valuestring != nullptr) {
        const char* s = item->valuestring;
        if (*s == '#') ++s;
        if (std::strlen(s) == 6) {
            char* end = nullptr;
            long v = std::strtol(s, &end, 16);
            if (end == s + 6) return static_cast<uint32_t>(v);
        }
    }
    if (cJSON_IsNumber(item)) return static_cast<uint32_t>(item->valueint);
    return fallback;
}

// ---- 工具：本机 IP（优先 STA，回退 AP）----
std::string GetLocalIp() {
    esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (netif == nullptr) netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    if (netif == nullptr) return "0.0.0.0";
    esp_netif_ip_info_t info;
    if (esp_netif_get_ip_info(netif, &info) != ESP_OK) return "0.0.0.0";
    char buf[16];
    snprintf(buf, sizeof(buf), IPSTR, IP2STR(&info.ip));
    return std::string(buf);
}

// ============================================================================
// 安全辅助：来源 IP、会话 token、CSRF、统一鉴权
// ============================================================================
// 通过 socket getpeername 取来源 IP（IPv4/IPv6 双栈）；失败返回 "unknown"
// 注意：CONFIG_LWIP_IPV6=y 时 httpd 用 PF_INET6 建 socket，IPv4 客户端以
//       ::ffff:a.b.c.d 形式出现。必须用 sockaddr_storage 按 ss_family 分派，
//       否则按 sockaddr_in 硬读会取到 sin6_flowinfo（0.0.0.0）→ LAN 白名单全灭。
std::string GetPeerIp(httpd_req_t* req) {
    int sock = httpd_req_to_sockfd(req);
    if (sock < 0) return "unknown";
    struct sockaddr_storage ss;
    socklen_t len = sizeof(ss);
    if (getpeername(sock, reinterpret_cast<struct sockaddr*>(&ss), &len) != 0) {
        return "unknown";
    }
    char buf[INET6_ADDRSTRLEN];   // 46 字节，兼容 IPv6 文本
    if (ss.ss_family == AF_INET) {
        auto* a4 = reinterpret_cast<struct sockaddr_in*>(&ss);
        if (inet_ntop(AF_INET, &a4->sin_addr, buf, sizeof(buf)) == nullptr) return "unknown";
        return std::string(buf);
    }
    if (ss.ss_family == AF_INET6) {
        auto* a6 = reinterpret_cast<struct sockaddr_in6*>(&ss);
        const uint8_t* b = reinterpret_cast<const uint8_t*>(&a6->sin6_addr);
        // IPv4-mapped (::ffff:a.b.c.d)：还原点分十进制，沿用 IPv4 白名单
        bool mapped = true;
        for (int i = 0; i < 10; ++i) {
            if (b[i] != 0) { mapped = false; break; }
        }
        if (mapped && b[10] == 0xff && b[11] == 0xff) {
            snprintf(buf, sizeof(buf), "%u.%u.%u.%u", b[12], b[13], b[14], b[15]);
            return std::string(buf);
        }
        if (inet_ntop(AF_INET6, &a6->sin6_addr, buf, sizeof(buf)) == nullptr) return "unknown";
        return std::string(buf);
    }
    return "unknown";
}

// 从请求头 X-Auth-Token 或 Cookie: moss_token=... 提取会话令牌
std::string GetRequestToken(httpd_req_t* req) {
    char buf[64];
    if (httpd_req_get_hdr_value_str(req, "X-Auth-Token", buf, sizeof(buf)) == ESP_OK) {
        buf[sizeof(buf) - 1] = '\0';
        return std::string(buf);
    }
    char cookie[256];
    if (httpd_req_get_hdr_value_str(req, "Cookie", cookie, sizeof(cookie)) == ESP_OK) {
        cookie[sizeof(cookie) - 1] = '\0';
        const char* p = std::strstr(cookie, "moss_token=");
        if (p != nullptr) {
            p += 11;
            const char* end = p;
            while (*end != '\0' && *end != ';' && *end != ' ') ++end;
            return std::string(p, static_cast<size_t>(end - p));
        }
    }
    return std::string();
}

bool HasCsrfHeader(httpd_req_t* req) {
    char hdr[32];
    if (httpd_req_get_hdr_value_str(req, "X-Requested-With", hdr, sizeof(hdr)) != ESP_OK) {
        return false;
    }
    hdr[sizeof(hdr) - 1] = '\0';
    return std::strcmp(hdr, "MOSS-Admin") == 0;
}

esp_err_t SendStatusError(httpd_req_t* req, const char* status, const char* message) {
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", false);
    cJSON_AddStringToObject(root, "message", message);
    httpd_resp_set_status(req, status);
    return SendJson(req, root);
}

bool IsLanAllowed(httpd_req_t* req) {
    auto& auth = AdminAuth::GetInstance();
    if (!auth.IsLanOnly()) return true;
    const std::string ip = GetPeerIp(req);
    if (ip == "unknown") return true;   // 取不到来源时不误杀
    return AdminAuth::IsLanIp(ip);
}

// 统一鉴权入口：write_op=true 表示会改变设备状态（要求 CSRF 头且非只读模式）
bool RequireAuth(httpd_req_t* req, bool write_op) {
    auto& auth = AdminAuth::GetInstance();
    if (!IsLanAllowed(req)) {
        SendStatusError(req, "403 Forbidden", "source IP not allowed (LAN only)");
        return false;
    }
    if (!auth.ValidateToken(GetRequestToken(req))) {
        SendStatusError(req, "401 Unauthorized", "unauthorized: login required");
        return false;
    }
    if (write_op) {
        if (!HasCsrfHeader(req)) {
            SendStatusError(req, "403 Forbidden", "csrf check failed: missing X-Requested-With");
            return false;
        }
        if (auth.IsReadOnly()) {
            SendStatusError(req, "403 Forbidden", "read-only mode enabled");
            return false;
        }
    }
    return true;
}

std::atomic<bool> g_ota_url_active{false};
std::string g_ota_url_error;
std::mutex g_ota_url_mutex;

bool ReadRequestExact(httpd_req_t* req, uint8_t* out, size_t size) {
    size_t offset = 0;
    while (offset < size) {
        int n = httpd_req_recv(req, reinterpret_cast<char*>(out + offset), static_cast<int>(size - offset));
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) return false;
        offset += static_cast<size_t>(n);
    }
    return true;
}

int ReadClientExact(esp_http_client_handle_t client, uint8_t* out, size_t size) {
    size_t offset = 0;
    while (offset < size) {
        int n = esp_http_client_read(client, reinterpret_cast<char*>(out + offset), static_cast<int>(size - offset));
        if (n <= 0) return static_cast<int>(offset);
        offset += static_cast<size_t>(n);
    }
    return static_cast<int>(offset);
}

bool AcquireOtaAction(bool& release_after) {
    release_after = false;
    auto& guard = ActionGuard::GetInstance();
    const std::string owner = guard.Owner();
    // LocalOTA.start already holds this owner for the server lifetime. Reuse that
    // reservation without releasing it when this individual HTTP request ends.
    if (owner == "local_ota") return true;
    if (!owner.empty()) return false;
    release_after = guard.AcquireExclusive("local_ota");
    return release_after;
}

void ReleaseOtaAction(bool release_after) {
    if (release_after) ActionGuard::GetInstance().Release("local_ota");
}

bool OtaForce(httpd_req_t* req) {
    char value[8]{};
    return httpd_req_get_hdr_value_str(req, "X-OTA-Force", value, sizeof(value)) == ESP_OK &&
           std::strcmp(value, "1") == 0;
}

bool OtaShaHeader(httpd_req_t* req, std::string& sha) {
    size_t n = httpd_req_get_hdr_value_len(req, "X-Firmware-SHA256");
    if (!n) return true;
    if (n > 64) return false;
    char value[65]{};
    if (httpd_req_get_hdr_value_str(req, "X-Firmware-SHA256", value, sizeof(value)) != ESP_OK) return false;
    sha.assign(value);
    return true;
}

void ScheduleRestart() {
    Application::GetInstance().Schedule([](){ vTaskDelay(pdMS_TO_TICKS(800)); esp_restart(); });
}

esp_err_t HandleOtaUpload(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    if (req->content_len < static_cast<int>(ota_logic::kMinImageSize))
        return SendStatusError(req, "400 Bad Request", "固件文件过小或缺少长度");
    bool release_guard = false;
    if (!AcquireOtaAction(release_guard)) {
        const std::string message = "设备正忙：" + ActionGuard::GetInstance().Owner();
        return SendStatusError(req, "409 Conflict", message.c_str());
    }
    bool session_started = false;
    auto fail = [&](int status, const std::string& message) {
        if (session_started) LocalOtaSessionAbort();
        LocalOtaSessionSetError(message);
        ReleaseOtaAction(release_guard);
        char code[40]; snprintf(code, sizeof(code), "%d %s", status,
            status == 409 ? "Conflict" : status == 413 ? "Payload Too Large" :
            status == 500 ? "Internal Server Error" : status == 503 ? "Service Unavailable" : "Bad Request");
        AdminAuth::GetInstance().Log(GetPeerIp(req), "ota_upload", message, false);
        return SendStatusError(req, code, message.c_str());
    };
    std::string sha;
    if (!OtaShaHeader(req, sha)) return fail(400, "SHA256 格式无效");
    std::vector<uint8_t> head(ota_logic::kMinImageSize);
    if (!ReadRequestExact(req, head.data(), head.size()))
        return fail(400, "读取固件头失败");
    int status = 400; std::string err;
    if (!LocalOtaSessionBegin(req->content_len, head.data(), head.size(), OtaForce(req), sha, status, err)) return fail(status, err);
    session_started = true;
    if (!LocalOtaSessionWrite(head.data(), head.size())) return fail(500, LocalOtaSessionError());
    size_t remaining = static_cast<size_t>(req->content_len) - head.size();
    std::vector<uint8_t> buf(4096);
    while (remaining) {
        int want = static_cast<int>(std::min(buf.size(), remaining));
        int got = httpd_req_recv(req, reinterpret_cast<char*>(buf.data()), want);
        if (got == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (got <= 0 || !LocalOtaSessionWrite(buf.data(), static_cast<size_t>(got))) return fail(500, "固件接收或写入失败");
        remaining -= static_cast<size_t>(got);
    }
    LocalOtaResult result;
    if (!LocalOtaSessionFinish(status, err, result)) return fail(status, err);
    ReleaseOtaAction(release_guard);
    AdminAuth::GetInstance().Log(GetPeerIp(req), "ota_upload", "firmware " + result.version + " -> " + result.slot, true);
    cJSON* root = MakeOk("固件写入成功，设备即将重启");
    cJSON_AddStringToObject(root, "version", result.version.c_str());
    cJSON_AddStringToObject(root, "slot", result.slot.c_str());
    esp_err_t rc = SendJson(req, root); ScheduleRestart(); return rc;
}

struct OtaUrlArgs { std::string url, sha; bool force; bool release_guard; };
void OtaUrlTask(void* opaque) {
    std::unique_ptr<OtaUrlArgs> args(static_cast<OtaUrlArgs*>(opaque));
    bool session_started = false;
    auto done = [&](const std::string& error) {
        { std::lock_guard<std::mutex> lock(g_ota_url_mutex); g_ota_url_error = error; }
        if (session_started) LocalOtaSessionAbort();
        LocalOtaSessionSetError(error);
        if (!error.empty()) AdminAuth::GetInstance().Log("url", "ota_url", error, false);
        ReleaseOtaAction(args->release_guard);
        g_ota_url_active.store(false); args.reset(); vTaskDelete(nullptr);
    };
    esp_http_client_config_t cfg{}; cfg.url = args->url.c_str(); cfg.timeout_ms = 20000; cfg.buffer_size = 4096;
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) { done("无法创建 URL 下载连接"); return; }
    esp_err_t rc = esp_http_client_open(client, 0);
    int64_t total64 = rc == ESP_OK ? esp_http_client_fetch_headers(client) : -1;
    if (rc != ESP_OK || total64 <= 0 || total64 > 0x7fffffff) { esp_http_client_close(client); esp_http_client_cleanup(client); done("固件 URL 无法读取或缺少 Content-Length"); return; }
    std::vector<uint8_t> head(ota_logic::kMinImageSize);
    int got = ReadClientExact(client, head.data(), head.size());
    int status = 400; std::string err;
    if (got != static_cast<int>(head.size()) || esp_http_client_get_status_code(client) != 200 ||
        !LocalOtaSessionBegin(static_cast<size_t>(total64), head.data(), head.size(), args->force, args->sha, status, err)) {
        esp_http_client_close(client); esp_http_client_cleanup(client); done(err.empty() ? "固件下载头无效" : err); return;
    }
    session_started = true;
    if (!LocalOtaSessionWrite(head.data(), head.size())) { esp_http_client_close(client); esp_http_client_cleanup(client); done("固件头写入失败"); return; }
    int64_t left = total64 - got; std::vector<uint8_t> buf(4096);
    while (left > 0) { int n = esp_http_client_read(client, reinterpret_cast<char*>(buf.data()), static_cast<int>(std::min<int64_t>(buf.size(), left))); if (n <= 0 || !LocalOtaSessionWrite(buf.data(), static_cast<size_t>(n))) { esp_http_client_close(client); esp_http_client_cleanup(client); done("固件下载中断或写入失败"); return; } left -= n; }
    esp_http_client_close(client); esp_http_client_cleanup(client);
    LocalOtaResult result;
    if (!LocalOtaSessionFinish(status, err, result)) { done(err); return; }
    AdminAuth::GetInstance().Log("url", "ota_url", "firmware " + result.version + " -> " + result.slot, true);
    { std::lock_guard<std::mutex> lock(g_ota_url_mutex); g_ota_url_error.clear(); }
    ReleaseOtaAction(args->release_guard); g_ota_url_active.store(false);
    ScheduleRestart(); args.reset(); vTaskDelete(nullptr);
}

esp_err_t HandleOtaUrl(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req); if (!body) return SendStatusError(req, "400 Bad Request", "JSON 请求体无效");
    std::string url = GetJsonString(body, "url");
    const bool force = OtaForce(req) || GetJsonInt(body, "force", 0) != 0;
    cJSON_Delete(body);
    if (url.rfind("http://", 0) != 0 || url.size() > 255) return SendStatusError(req, "400 Bad Request", "仅支持有效的 http:// 固件地址");
    bool expected = false;
    if (!g_ota_url_active.compare_exchange_strong(expected, true)) return SendStatusError(req, "409 Conflict", "URL 升级正在进行");
    bool release_guard = false;
    if (!AcquireOtaAction(release_guard)) { g_ota_url_active.store(false); return SendStatusError(req, "409 Conflict", "设备正忙"); }
    auto* args = new (std::nothrow) OtaUrlArgs{url, "", force, release_guard};
    if (!args || !OtaShaHeader(req, args->sha)) { delete args; ReleaseOtaAction(release_guard); g_ota_url_active.store(false); return SendStatusError(req, "400 Bad Request", "SHA256 格式无效"); }
    if (xTaskCreate(OtaUrlTask, "admin_ota_url", 8192, args, 5, nullptr) != pdPASS) { delete args; ReleaseOtaAction(release_guard); g_ota_url_active.store(false); return SendStatusError(req, "503 Service Unavailable", "无法启动固件下载任务"); }
    return SendJson(req, MakeOk("已开始从 URL 下载并安装固件"));
}

esp_err_t HandleOtaStatus(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;
    bool active = false; size_t written = 0, total = 0; LocalOtaSessionProgress(active, written, total);
    const auto* running = esp_ota_get_running_partition(); const auto* boot = esp_ota_get_boot_partition();
    cJSON* root = cJSON_CreateObject(); cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "active", active || g_ota_url_active.load()); cJSON_AddNumberToObject(root, "written", written); cJSON_AddNumberToObject(root, "total", total);
    cJSON_AddNumberToObject(root, "percent", total ? (100 * written / total) : 0);
    const esp_app_desc_t* app = esp_app_get_description();
    cJSON_AddStringToObject(root, "current_version", app ? app->version : LocalOtaLastVersion());
    const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);
    cJSON_AddStringToObject(root, "running_partition", running ? running->label : ""); cJSON_AddStringToObject(root, "target_partition", target ? target->label : (boot ? boot->label : ""));
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    const bool rollback_available = running && esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
    cJSON_AddBoolToObject(root, "rollback_available", rollback_available);
    std::string error = LocalOtaSessionError(); { std::lock_guard<std::mutex> lock(g_ota_url_mutex); if (!g_ota_url_error.empty()) error = g_ota_url_error; }
    cJSON_AddStringToObject(root, "last_error", error.c_str()); return SendJson(req, root);
}

esp_err_t HandleOtaRollback(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    auto* running = esp_ota_get_running_partition(); esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    if (!running || esp_ota_get_state_partition(running, &state) != ESP_OK || state != ESP_OTA_IMG_PENDING_VERIFY)
        return SendStatusError(req, "409 Conflict", "当前固件没有待确认的回滚状态");
    AdminAuth::GetInstance().Log(GetPeerIp(req), "ota_rollback", "rollback requested", true);
    esp_err_t rc = SendJson(req, MakeOk("正在回滚并重启"));
    Application::GetInstance().Schedule([](){ vTaskDelay(pdMS_TO_TICKS(800)); esp_ota_mark_app_invalid_rollback_and_reboot(); }); return rc;
}

// ============================================================================
// OPTIONS /* —— 跨域预检（CORS preflight）
// ============================================================================
// 浏览器从电脑上的静态预览页 fetch 真机接口时，POST 带 application/json
// 属于"非简单请求"，会先发 OPTIONS 预检。若设备不响应，POST 会被浏览器拦截。
// 这里对任意路径的 OPTIONS 统一返回允许的头与方法，使静态页可直连真机。
// 安全提示：除 OPTIONS 与页面本身外，所有接口都需要登录后的 X-Auth-Token。
esp_err_t HandleOptions(httpd_req_t* req) {
    httpd_resp_set_status(req, "204 No Content");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Headers",
                       "Content-Type, X-Auth-Token, X-Requested-With, X-OTA-Force, X-Firmware-SHA256");
    httpd_resp_set_hdr(req, "Access-Control-Max-Age", "86400");
    httpd_resp_set_hdr(req, "Content-Length", "0");
    return httpd_resp_send(req, nullptr, 0);
}

// ============================================================================
// GET / —— 管理界面（公开，仅受仅局域网开关约束）
// ============================================================================
esp_err_t HandleRoot(httpd_req_t* req) {
    if (!IsLanAllowed(req)) {
        return SendStatusError(req, "403 Forbidden", "source IP not allowed (LAN only)");
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, ADMIN_PAGE_HTML, HTTPD_RESP_USE_STRLEN);
}

// ---- 工具：把 esp_chip_model_t 转成可读名称 ----
const char* GetChipName() {
    esp_chip_info_t info;
    esp_chip_info(&info);
    switch (info.model) {
        case CHIP_ESP32:     return "ESP32";
        case CHIP_ESP32S2:   return "ESP32-S2";
        case CHIP_ESP32S3:   return "ESP32-S3";
        case CHIP_ESP32C3:   return "ESP32-C3";
        case CHIP_ESP32C6:   return "ESP32-C6";
        case CHIP_ESP32H2:   return "ESP32-H2";
        case CHIP_ESP32P4:   return "ESP32-P4";
        default:             return "Unknown";
    }
}

// ---- 工具：把 tick 转成 "1d 2h 3m 4s" 运行时长 ----
std::string FormatUptime() {
    // FreeRTOS tick 频率在 IDF 中固定为 100Hz（configTICK_RATE_HZ=100）
    uint32_t seconds = xTaskGetTickCount() / 100;
    uint32_t days = seconds / 86400;
    uint32_t hours = (seconds % 86400) / 3600;
    uint32_t mins = (seconds % 3600) / 60;
    uint32_t secs = seconds % 60;
    char buf[48];
    // 用 PRIu32 保证 uint32_t 在 xtensa(unsigned long) 上格式正确，避免 -Werror=format
    snprintf(buf, sizeof(buf),
             "%" PRIu32 "d %" PRIu32 "h %" PRIu32 "m %" PRIu32 "s",
             days, hours, mins, secs);
    return std::string(buf);
}

// ============================================================================
// GET /api/status —— 状态聚合（完整字段说明见 wiki/Logs-and-Status.md）
// ---------------------------------------------------------------------------
// 前端每 2 秒轮询，返回当前瞬时值；所有字段与文档保持一致：
//   ok             bool  请求成功标志（与其他 API 统一）
//   device_state   int   框架 DeviceState 枚举 0..11（详见 wiki/Logs-and-Status.md）
//   voice_detected bool  是否检测到人声
//   ip             string STA 优先、AP 回退的本机 IPv4
//   board          string 固定 "esp-550w"（OTA 通道标识，勿改）
//   action_owner   string 当前持有独占动作的模块（空=无）
//   camera         object 摄像头配置（CameraConfig::ToJson）
//   battery        {level, charging, discharging, mv} 电量百分比/充放电/电压
//   motor          {horizontal, vertical, busy, horizontal_busy,
//                   vertical_busy, rpm} 云台双轴角度、忙状态与转速
//   led            {red_breath_level, brightness, effect, overlay, color,
//                   period_ms, sub_override, sub_effect, sub_color,
//                   sub_period_ms, sub_brightness} 主副灯链状态
//   skyeye         bool  天眼推流是否运行
//   skyeye_clients int   天眼当前客户端数
//   skyeye_url     string 天眼流地址（含 /stream）
//   version        {firmware, hardware, hardware_detected, board_marker,
//                   idf, board} 固件/硬件/SDK 版本
//   system         {chip, cores, chip_revision, flash_mb, psram,
//                   heap_free_kb, heap_total_kb, heap_min_kb, psram_free_kb,
//                   uptime, wifi_rssi} 芯片/内存/运行时长/WiFi 信号
// 数据来源分散在 Application / PowerManager / StepperMotor / MossLedStrip /
//         SkyEyeStreamServer / ActionGuard 等单例，此处只读不写，无副作用。
// ---------------------------------------------------------------------------
esp_err_t HandleStatus(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);

    auto& app = Application::GetInstance();
    cJSON_AddNumberToObject(root, "device_state", static_cast<int>(app.GetDeviceState()));
    cJSON_AddBoolToObject(root, "voice_detected", app.IsVoiceDetected());

    int battery = 0;
    bool charging = false, discharging = false;
    PowerManager::GetInstance().ReadBatteryLevel(battery, charging, discharging);
    cJSON* bat = cJSON_CreateObject();
    cJSON_AddNumberToObject(bat, "level", battery);
    cJSON_AddBoolToObject(bat, "charging", charging);
    cJSON_AddBoolToObject(bat, "discharging", discharging);
    cJSON_AddNumberToObject(bat, "mv", PowerManager::GetInstance().ReadBatteryMv());
    cJSON_AddItemToObject(root, "battery", bat);

    cJSON_AddStringToObject(root, "ip", GetLocalIp().c_str());
    cJSON_AddStringToObject(root, "board", ESP550W_BOARD_TYPE);

    // 摄像头配置与独占动作持有者
    cJSON* cam = cJSON_Parse(CameraConfig::GetInstance().ToJson().c_str());
    if (cam != nullptr) cJSON_AddItemToObject(root, "camera", cam);
    std::string action_owner = ActionGuard::GetInstance().Owner();
    cJSON_AddStringToObject(root, "action_owner", action_owner.c_str());

    float h = 0, v = 0;
    StepperMotor::GetInstance().GetAngles(h, v);
    cJSON* motor = cJSON_CreateObject();
    cJSON_AddNumberToObject(motor, "horizontal", h);
    cJSON_AddNumberToObject(motor, "vertical", v);
    cJSON_AddBoolToObject(motor, "busy", StepperMotor::GetInstance().IsBusy());
    cJSON_AddBoolToObject(motor, "horizontal_busy", StepperMotor::GetInstance().IsAxisBusy(StepperMotor::Axis::Horizontal));
    cJSON_AddBoolToObject(motor, "vertical_busy", StepperMotor::GetInstance().IsAxisBusy(StepperMotor::Axis::Vertical));
    cJSON_AddNumberToObject(motor, "rpm", StepperMotor::GetInstance().GetSpeed());
    cJSON_AddNumberToObject(motor, "align_threshold_deg",
                            StepperMotor::GetInstance().GetAlignThresholdDeg());
    cJSON_AddItemToObject(root, "motor", motor);

    auto& led_strip = MossLedStrip::GetInstance();
    cJSON* led = cJSON_CreateObject();
    const int red_level = led_strip.GetRedBreathLevel();
    cJSON_AddNumberToObject(led, "red_breath_level", red_level);
    cJSON_AddNumberToObject(led, "brightness", led_strip.GetBrightness());
    const char* led_effect = "auto";
    if (red_level == 2) {
        led_effect = "red_solid";
    } else if (red_level == 1) {
        led_effect = "red_breath";
    } else if (led_strip.IsOverlay()) {
        led_effect = led_strip.IsPersistent()
                         ? MossLedStrip::EffectName(led_strip.GetEffect())
                         : "pulse";
    }
    cJSON_AddStringToObject(led, "effect", led_effect);
    cJSON_AddBoolToObject(led, "overlay", led_strip.IsOverlay());
    char led_color[8];
    snprintf(led_color, sizeof(led_color), "#%06x", static_cast<unsigned>(led_strip.GetEffectColor() & 0xFFFFFF));
    cJSON_AddStringToObject(led, "color", led_color);
    cJSON_AddNumberToObject(led, "period_ms", led_strip.GetEffectPeriodMs());
    // ---- 副灯链（GPIO7）独立状态 ----
    // sub_override=true 表示副链脱离主链镜像、使用自己的效果/颜色/周期/亮度；
    // false 时 sub_effect="mirror"，副链跟随主链相位。
    const bool sub_ov = led_strip.IsSubOverridden();
    cJSON_AddBoolToObject(led, "sub_override", sub_ov);
    cJSON_AddStringToObject(led, "sub_effect",
                            sub_ov ? MossLedStrip::EffectName(led_strip.GetSubEffect()) : "mirror");
    char sub_color[8];
    snprintf(sub_color, sizeof(sub_color), "#%06x", sub_ov ? static_cast<unsigned>(led_strip.GetSubColor() & 0xFFFFFF) : 0u);
    cJSON_AddStringToObject(led, "sub_color", sub_color);
    cJSON_AddNumberToObject(led, "sub_period_ms", sub_ov ? led_strip.GetSubPeriodMs() : 0);
    cJSON_AddNumberToObject(led, "sub_brightness", led_strip.GetChainBrightness(LedTarget::Sub));
    cJSON_AddItemToObject(root, "led", led);

    cJSON_AddBoolToObject(root, "skyeye", IsSkyEyeRunning());
    auto& skyeye = SkyEyeStreamServer::GetInstance();
    cJSON_AddNumberToObject(root, "skyeye_clients", skyeye.GetClientCount());
    std::string skyeye_url = skyeye.GetAccessUrl() + "stream";
    cJSON_AddStringToObject(root, "skyeye_url", skyeye_url.c_str());
    // 天眼五档清晰度当前档位与有效采集帧率（无人观看时 effective_fps=0 自动停采）
    const int sky_preset = skyeye.GetQualityPreset();
    cJSON_AddNumberToObject(root, "skyeye_preset", sky_preset);
    cJSON_AddStringToObject(root, "skyeye_preset_key", skyeye_presets::Key(sky_preset));
    cJSON_AddStringToObject(root, "skyeye_preset_label", skyeye_presets::Label(sky_preset));
    cJSON_AddNumberToObject(root, "skyeye_effective_fps", skyeye.GetEffectiveFps());
    cJSON_AddNumberToObject(root, "skyeye_frame_interval_ms", skyeye.GetFrameIntervalMs());

    // ---- display：OLED 方向 / 熄屏 / 总开关状态（官方内测版四档方向 + 屏幕灯光总开关）----
    {
        cJSON* disp = cJSON_CreateObject();
        MossOledDisplay* oled = MossOledDisplay::GetActive();
        const int orient = oled != nullptr ? oled->GetOrientation() : display_logic::kDefaultOrientation;
        cJSON_AddBoolToObject(disp, "oled", oled != nullptr);
        cJSON_AddNumberToObject(disp, "orientation", orient);
        cJSON_AddStringToObject(disp, "orientation_name", display_logic::OrientationName(orient));
        cJSON_AddStringToObject(disp, "orientation_label", display_logic::OrientationLabel(orient));
        cJSON_AddBoolToObject(disp, "portrait", display_logic::IsPortrait(orient));
        cJSON_AddBoolToObject(disp, "screen_on", oled != nullptr && oled->IsScreenOn());
        cJSON_AddNumberToObject(disp, "idle_timeout_sec",
                                oled != nullptr ? oled->GetIdleTimeoutSec() : display_logic::kDefaultIdleSec);
        cJSON_AddBoolToObject(disp, "master_on", DeviceSwitches::GetInstance().IsEnabled());
        cJSON_AddItemToObject(root, "display", disp);
    }
    cJSON_AddBoolToObject(root, "av_on", DeviceSwitches::GetInstance().IsEnabled());

    // ---- face_follow：人脸跟随服务状态（运行/连接/参数）----
    {
        cJSON* ff = cJSON_Parse(FaceFollow::GetInstance().BuildStatusJson().c_str());
        if (ff != nullptr) cJSON_AddItemToObject(root, "face_follow", ff);
    }

    // ---- version：固件 / 硬件 / SDK 版本 ----
    cJSON* ver = cJSON_CreateObject();
    cJSON_AddStringToObject(ver, "firmware", FW_VERSION);              // 复刻固件版本
    cJSON_AddStringToObject(ver, "hardware", ESP550W_HW_VERSION);      // 硬件板型版本
    std::string hw_detected = DetectHardwareVersion();
    cJSON_AddStringToObject(ver, "hardware_detected", hw_detected.c_str()); // 按批次标记推断的版本
    std::string board_marker = ReadBoardMarker();
    cJSON_AddStringToObject(ver, "board_marker", board_marker.c_str());     // 硬件批次标记（空=未写）
    cJSON_AddStringToObject(ver, "idf", esp_get_idf_version());        // ESP-IDF 版本
    cJSON_AddStringToObject(ver, "board", ESP550W_BOARD_TYPE);         // 板型标识
    cJSON_AddItemToObject(root, "version", ver);

    // ---- system：芯片 / 内存 / 运行时长 / WiFi 信号 ----
    cJSON* sys = cJSON_CreateObject();
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    cJSON_AddStringToObject(sys, "chip", GetChipName());
    cJSON_AddNumberToObject(sys, "cores", chip.cores);
    cJSON_AddNumberToObject(sys, "chip_revision", chip.revision);
    // IDF v6 的 esp_chip_info_t 已无 flash_size 字段；按 N16R8 标称 16MB 填写
    cJSON_AddNumberToObject(sys, "flash_mb", 16);
    // PSRAM 是否可用：以 SPIRAM 堆总量判断，比 features 位更可靠
    bool psram_ok = heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0;
    cJSON_AddBoolToObject(sys, "psram", psram_ok);
    cJSON_AddNumberToObject(sys, "heap_free_kb", esp_get_free_heap_size() / 1024);
    // 堆总量（真实值）：供前端「堆内存环形小表」做 free/total 比例，不虚构分母。
    // MALLOC_CAP_8BIT 覆盖内部 SRAM + PSRAM，与 esp_get_free_heap_size() 口径一致。
    cJSON_AddNumberToObject(sys, "heap_total_kb", heap_caps_get_total_size(MALLOC_CAP_8BIT) / 1024);
    cJSON_AddNumberToObject(sys, "heap_min_kb", esp_get_minimum_free_heap_size() / 1024);
    cJSON_AddNumberToObject(sys, "psram_free_kb", heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
    cJSON_AddStringToObject(sys, "uptime", FormatUptime().c_str());

    // WiFi RSSI：仅 STA 已连接时有意义，未连接填 0 由前端显示"—"
    wifi_ap_record_t ap;
    int rssi = 0;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) rssi = ap.rssi;
    cJSON_AddNumberToObject(sys, "wifi_rssi", rssi);
    cJSON_AddItemToObject(root, "system", sys);

    return SendJson(req, root);
}

// ============================================================================
// GET /api/wakeword —— 查询当前唤醒词配置
// ============================================================================
esp_err_t HandleWakeWordGet(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;
    std::string json = WakeWordConfig::GetInstance().GetJson();
    cJSON* root = cJSON_Parse(json.c_str());
    if (root == nullptr) return SendError(req, "wake word config unavailable");
    cJSON_AddBoolToObject(root, "ok", true);
    return SendJson(req, root);
}

// ============================================================================
// POST /api/wakeword —— 修改唤醒词（NVS 持久化 + 运行时应用）
// body: { pinyin, display, threshold }  或  { reset: true }
// ============================================================================
esp_err_t HandleWakeWordPost(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");

    bool applied = false;
    bool saved = false;
    if (GetJsonInt(body, "reset", 0) != 0) {
        saved = WakeWordConfig::GetInstance().ResetToDefault(applied);
    } else {
        const char* pinyin = GetJsonString(body, "pinyin", "");
        const char* display = GetJsonString(body, "display", "");
        int threshold = GetJsonInt(body, "threshold", WakeWordConfig::DefaultThreshold());
        saved = WakeWordConfig::GetInstance().SaveAndApply(pinyin, display, threshold, applied);
    }
    cJSON_Delete(body);

    AdminAuth::GetInstance().Log(GetPeerIp(req), "wakeword",
                                 saved ? "saved" : "failed", saved);
    if (!saved) return SendError(req, "save failed (empty pinyin?)");

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "applied", applied);
    cJSON_AddStringToObject(root, "message", applied
        ? "wake word saved and applied"
        : "wake word saved; MultiNet engine not active, takes effect after rebuild/switch");
    return SendJson(req, root);
}

// ============================================================================
// GET /api/track —— 查询人形追踪状态
// ============================================================================
esp_err_t HandleTrackGet(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;
    TrackStatus st = PersonTrack::GetInstance().GetStatus();
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "running", st.running);
    cJSON_AddBoolToObject(root, "has_target", st.has_target);
    cJSON_AddNumberToObject(root, "track_id", st.track_id);
    cJSON_AddNumberToObject(root, "cx", st.cx);
    cJSON_AddNumberToObject(root, "cy", st.cy);
    cJSON_AddNumberToObject(root, "missed", st.missed);
    cJSON_AddNumberToObject(root, "frames", (double)st.frames);
    cJSON_AddNumberToObject(root, "fps", st.fps_x100 / 100.0);
    // PID 参数：新字段 ×100（0.01 精度），保留 kp_x10 兼容旧前端
    cJSON_AddNumberToObject(root, "kp_x100", (int)(st.kp * 100));
    cJSON_AddNumberToObject(root, "ki_x100", (int)(st.ki * 100));
    cJSON_AddNumberToObject(root, "kd_x100", (int)(st.kd * 100));
    cJSON_AddNumberToObject(root, "kp_x10", (int)(st.kp * 10));
    cJSON_AddNumberToObject(root, "deadzone_x100", (int)(st.deadzone * 100));
    cJSON_AddNumberToObject(root, "threshold_x100", (int)(st.threshold * 100));
    // 闭环遥测：实际角度 / 目标角度 / 视线角误差（度）/ 角速度指令（度/秒）
    cJSON_AddNumberToObject(root, "angle_h", st.angle_h);
    cJSON_AddNumberToObject(root, "angle_v", st.angle_v);
    cJSON_AddNumberToObject(root, "target_h", st.target_h);
    cJSON_AddNumberToObject(root, "target_v", st.target_v);
    cJSON_AddNumberToObject(root, "err_h", st.err_h);
    cJSON_AddNumberToObject(root, "err_v", st.err_v);
    cJSON_AddNumberToObject(root, "rate_h", st.rate_h);
    cJSON_AddNumberToObject(root, "rate_v", st.rate_v);
    cJSON_AddBoolToObject(root, "saturated", st.saturated);
    cJSON_AddBoolToObject(root, "tilt_enabled", st.tilt_enabled);
    cJSON_AddBoolToObject(root, "available", true);
    return SendJson(req, root);
}

// ============================================================================
// POST /api/track —— 控制人形追踪
// body: { start:true/false } 开/停；或 PID/检测参数：
//       { kp_x10, ki_x10, kd_x10, deadzone_x100, threshold_x100 }
// 数值统一用整数放大传递，避免引入浮点解析 helper。
// ============================================================================
esp_err_t HandleTrackPost(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");

    auto& track = PersonTrack::GetInstance();
    bool start = GetJsonInt(body, "start", -1);
    if (start == 1) {
        esp_err_t err = track.Start();
        if (err != ESP_OK) { cJSON_Delete(body); return SendError(req, "track start failed (camera?)"); }
    } else if (start == 0) {
        track.Stop();
    }

    // 可选：检测阈值（整数百分比，如 55 表示 0.55）
    if (cJSON_HasObjectItem(body, "threshold_x100")) {
        int t = GetJsonInt(body, "threshold_x100", 55);
        track.SetScoreThreshold(t / 100.0f);
    }

    // 可选：闭环 PID 参数。以当前值为基线做局部更新（只传一个字段也能生效）。
    // 新字段 ×100：kp_x100 / ki_x100 / kd_x100；兼容旧字段 kp_x10 / ki_x10 / kd_x10。
    // deadzone_x100：死区百分比（5 表示 0.05 归一化误差）。
    TrackStatus cur = track.GetStatus();
    float kp = cur.kp, ki = cur.ki, kd = cur.kd, dz = cur.deadzone;
    bool gains_changed = false;
    if (cJSON_HasObjectItem(body, "kp_x100")) {
        kp = GetJsonInt(body, "kp_x100", (int)(kp * 100)) / 100.0f; gains_changed = true;
    } else if (cJSON_HasObjectItem(body, "kp_x10")) {
        kp = GetJsonInt(body, "kp_x10", (int)(kp * 10)) / 10.0f; gains_changed = true;
    }
    if (cJSON_HasObjectItem(body, "ki_x100")) {
        ki = GetJsonInt(body, "ki_x100", (int)(ki * 100)) / 100.0f; gains_changed = true;
    } else if (cJSON_HasObjectItem(body, "ki_x10")) {
        ki = GetJsonInt(body, "ki_x10", (int)(ki * 10)) / 10.0f; gains_changed = true;
    }
    if (cJSON_HasObjectItem(body, "kd_x100")) {
        kd = GetJsonInt(body, "kd_x100", (int)(kd * 100)) / 100.0f; gains_changed = true;
    } else if (cJSON_HasObjectItem(body, "kd_x10")) {
        kd = GetJsonInt(body, "kd_x10", (int)(kd * 10)) / 10.0f; gains_changed = true;
    }
    if (cJSON_HasObjectItem(body, "deadzone_x100")) {
        dz = GetJsonInt(body, "deadzone_x100", (int)(dz * 100)) / 100.0f; gains_changed = true;
    }
    // 参数合法性校验：Kp 0.10-5.00，Ki/Kd 0-5.00，死区 0-0.30
    if (gains_changed) {
        bool valid = kp >= 0.10f && kp <= 5.0f && ki >= 0.0f && ki <= 5.0f &&
                     kd >= 0.0f && kd <= 5.0f && dz >= 0.0f && dz <= 0.30f;
        if (!valid) {
            cJSON_Delete(body);
            return SendError(req, "track PID out of range (kp 0.1-5, ki/kd 0-5, deadzone 0-0.30)");
        }
        track.SetPidGains(kp, ki, kd, dz);
    }
    // 可选：垂直轴跟随开关（1 开 / 0 关）
    if (cJSON_HasObjectItem(body, "tilt")) {
        track.SetTiltEnabled(GetJsonInt(body, "tilt", 1) != 0);
    }
    cJSON_Delete(body);

    AdminAuth::GetInstance().Log(GetPeerIp(req), "track",
                                 start == 1 ? "start" : "config", true);
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "message", "track config applied");
    return SendJson(req, root);
}

// ============================================================================
// POST /api/led —— 灯效控制
// ============================================================================
// ---------------------------------------------------------------------------
// POST /api/led —— 灯效控制（支持两条灯链独立控制）
// body: { target?, effect?, color?, period|period_ms?, brightness? }
//   target      main / sub / both（默认 both，兼容旧接口）
//   effect      off / solid / blink / breath / rainbow / chase / knightrider / pulse / auto
//               - target=sub 时 auto 表示清除副链覆盖、恢复镜像主链（也可用 mirror）
//               - auto 清除手动覆盖，恢复设备状态灯效（天眼红灯仍优先）
//   color       "#RRGGBB" 或十进制整数，默认 0x00FFFF（青）
//   period/period_ms  周期毫秒，默认 1000（钳位 50~10000，兼容文档旧字段 period_ms）
//   brightness  亮度 0~255，作用于 target 对应灯链；仅传 brightness 时只调亮度不改效果
// 说明：
//   - target=main 只改主链；target=both 会同时清除副链独立覆盖（整机统一）；
//   - 副链进入独立覆盖后，主链/设备状态变化不影响副链；天眼红灯期间仍强制两链红灯；
//   - 副链 pulse 以 Breath 效果常驻实现（副链无一次性到期回退，用 auto 清除）。
// ---------------------------------------------------------------------------
esp_err_t HandleLed(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");

    auto& strip = MossLedStrip::GetInstance();
    const std::string ip = GetPeerIp(req);

    // ---- 解析目标灯链 ----
    const char* target_str = GetJsonString(body, "target", "both");
    LedTarget target = LedTarget::Both;
    if (std::strcmp(target_str, "main") == 0)      target = LedTarget::Main;
    else if (std::strcmp(target_str, "sub") == 0)  target = LedTarget::Sub;
    else if (std::strcmp(target_str, "both") == 0) target = LedTarget::Both;
    else {
        cJSON_Delete(body);
        return SendStatusError(req, "400 Bad Request", "target must be main/sub/both");
    }

    // 可选：仅调整亮度（请求体不含 effect 字段）
    cJSON* eff_item = cJSON_GetObjectItemCaseSensitive(body, "effect");
    cJSON* br_item = cJSON_GetObjectItemCaseSensitive(body, "brightness");
    if (eff_item == nullptr) {
        if (!cJSON_IsNumber(br_item)) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request", "effect or brightness required");
        }
        int b = br_item->valueint;
        if (b < 0) b = 0;
        if (b > 255) b = 255;
        strip.SetChainBrightness(target, static_cast<uint8_t>(b));
        cJSON_Delete(body);
        AdminAuth::GetInstance().Log(ip, "led",
            std::string("brightness=") + std::to_string(b) + " target=" + target_str, true);
        return SendJson(req, MakeOk("brightness applied"));
    }
    if (!cJSON_IsString(eff_item) || eff_item->valuestring == nullptr) {
        cJSON_Delete(body);
        return SendStatusError(req, "400 Bad Request", "effect must be a string");
    }
    const char* effect = eff_item->valuestring;

    if (cJSON_IsNumber(br_item)) {
        int b = br_item->valueint;
        if (b < 0) b = 0;
        if (b > 255) b = 255;
        strip.SetChainBrightness(target, static_cast<uint8_t>(b));
    }

    int period_val = GetJsonInt(body, "period", GetJsonInt(body, "period_ms", 1000));
    if (period_val < 50) period_val = 50;
    if (period_val > 10000) period_val = 10000;
    uint16_t period = static_cast<uint16_t>(period_val);
    uint32_t color = ParseColor(body, "color", 0x00FFFF);

    // ---- 副灯链独立控制 ----
    if (target == LedTarget::Sub) {
        if (std::strcmp(effect, "auto") == 0 || std::strcmp(effect, "mirror") == 0) {
            strip.ClearSubOverride();
            cJSON_Delete(body);
            AdminAuth::GetInstance().Log(ip, "led", "sub=mirror", true);
            return SendJson(req, MakeOk("sub strip follows main again"));
        }
        MossLedEffect e = MossLedEffect::Solid;
        if      (std::strcmp(effect, "off") == 0)         e = MossLedEffect::Off;
        else if (std::strcmp(effect, "solid") == 0)       e = MossLedEffect::Solid;
        else if (std::strcmp(effect, "blink") == 0)       e = MossLedEffect::Blink;
        else if (std::strcmp(effect, "breath") == 0)      e = MossLedEffect::Breath;
        else if (std::strcmp(effect, "pulse") == 0)       e = MossLedEffect::Breath;
        else if (std::strcmp(effect, "rainbow") == 0)     e = MossLedEffect::Rainbow;
        else if (std::strcmp(effect, "chase") == 0)       e = MossLedEffect::Chase;
        else if (std::strcmp(effect, "knightrider") == 0) e = MossLedEffect::KnightRider;
        else {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request",
                                   "invalid effect (off/solid/blink/breath/rainbow/chase/knightrider/pulse/auto)");
        }
        strip.PlayEffectOn(LedTarget::Sub, e, color, period, true);
        cJSON_Delete(body);
        AdminAuth::GetInstance().Log(ip, "led", std::string("sub effect=") + effect, true);
        return SendJson(req, MakeOk("sub strip effect applied"));
    }

    // ---- 主链 / 整机 ----
    if (std::strcmp(effect, "auto") == 0) {
        strip.ClearOverlay();
        cJSON_Delete(body);
        AdminAuth::GetInstance().Log(ip, "led", "effect=auto", true);
        return SendJson(req, MakeOk("auto led effect restored"));
    }
    if (std::strcmp(effect, "pulse") == 0) {
        if (target == LedTarget::Both) strip.ClearSubOverride();
        strip.Pulse(color, period);
        cJSON_Delete(body);
        AdminAuth::GetInstance().Log(ip, "led", "effect=pulse", true);
        return SendJson(req, MakeOk("pulse played"));
    }

    MossLedEffect e = MossLedEffect::Solid;
    if      (std::strcmp(effect, "off") == 0)         e = MossLedEffect::Off;
    else if (std::strcmp(effect, "solid") == 0)       e = MossLedEffect::Solid;
    else if (std::strcmp(effect, "blink") == 0)       e = MossLedEffect::Blink;
    else if (std::strcmp(effect, "breath") == 0)      e = MossLedEffect::Breath;
    else if (std::strcmp(effect, "rainbow") == 0)     e = MossLedEffect::Rainbow;
    else if (std::strcmp(effect, "chase") == 0)       e = MossLedEffect::Chase;
    else if (std::strcmp(effect, "knightrider") == 0) e = MossLedEffect::KnightRider;
    else {
        cJSON_Delete(body);
        return SendStatusError(req, "400 Bad Request",
                               "invalid effect (off/solid/blink/breath/rainbow/chase/knightrider/pulse/auto)");
    }

    strip.PlayEffectOn(target, e, color, period, true);
    cJSON_Delete(body);
    AdminAuth::GetInstance().Log(ip, "led",
        std::string("effect=") + effect + " target=" + target_str, true);
    return SendJson(req, MakeOk("led effect applied"));
}

// ============================================================================
// GET /api/led —— 查询当前灯效（含副灯链独立状态）
// ============================================================================
esp_err_t HandleLedGet(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;
    auto& s = MossLedStrip::GetInstance();
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    const int red = s.GetRedBreathLevel();
    cJSON_AddNumberToObject(root, "red_breath_level", red);
    cJSON_AddNumberToObject(root, "brightness", s.GetBrightness());
    const char* eff = "auto";
    if (red == 2) eff = "red_solid";
    else if (red == 1) eff = "red_breath";
    else if (s.IsOverlay()) eff = s.IsPersistent() ? MossLedStrip::EffectName(s.GetEffect()) : "pulse";
    cJSON_AddStringToObject(root, "effect", eff);
    char color[8];
    snprintf(color, sizeof(color), "#%06x", static_cast<unsigned>(s.GetEffectColor() & 0xFFFFFF));
    cJSON_AddStringToObject(root, "color", color);
    cJSON_AddNumberToObject(root, "period_ms", s.GetEffectPeriodMs());
    const bool sub_ov = s.IsSubOverridden();
    cJSON_AddBoolToObject(root, "sub_override", sub_ov);
    cJSON_AddStringToObject(root, "sub_effect", sub_ov ? MossLedStrip::EffectName(s.GetSubEffect()) : "mirror");
    char scolor[8];
    snprintf(scolor, sizeof(scolor), "#%06x", sub_ov ? static_cast<unsigned>(s.GetSubColor() & 0xFFFFFF) : 0u);
    cJSON_AddStringToObject(root, "sub_color", scolor);
    cJSON_AddNumberToObject(root, "sub_period_ms", sub_ov ? s.GetSubPeriodMs() : 0);
    cJSON_AddNumberToObject(root, "sub_brightness", s.GetChainBrightness(LedTarget::Sub));
    return SendJson(req, root);
}

// ============================================================================
// POST /api/led/red —— 天眼红色呼吸等级（反编译 FUN_4201b418）
// ============================================================================
esp_err_t HandleLedRed(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");
    int level = GetJsonInt(body, "level", 0);
    if (level < 0 || level > 2) {
        cJSON_Delete(body);
        return SendError(req, "level must be 0/1/2");
    }
    MossLedStrip::GetInstance().SetRedBreathLevel(level);
    cJSON_Delete(body);
    AdminAuth::GetInstance().Log(GetPeerIp(req), "led/red",
                                 std::string("level=") + std::to_string(level), true);
    return SendJson(req, MakeOk("red breath level set"));
}

// ============================================================================
// GET /api/motor —— 查询云台状态与对准自动停转阈值
// ============================================================================
esp_err_t HandleMotorGet(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;
    auto& motor = StepperMotor::GetInstance();
    float h = 0, v = 0;
    motor.GetAngles(h, v);
    cJSON* root = MakeOk("ok");
    cJSON_AddNumberToObject(root, "horizontal", h);
    cJSON_AddNumberToObject(root, "vertical", v);
    cJSON_AddBoolToObject(root, "busy", motor.IsBusy());
    cJSON_AddNumberToObject(root, "rpm", motor.GetSpeed());
    cJSON_AddNumberToObject(root, "align_threshold_deg", motor.GetAlignThresholdDeg());
    return SendJson(req, root);
}

// ============================================================================
// POST /api/motor —— 电机旋转 / 设置对准阈值
// body: { axis, angle, direction, speed } 或 { align_threshold_deg }
// ============================================================================
esp_err_t HandleMotor(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");

    // 对准自动停转阈值（官方内测版：阈值可调）：0.05°~2.0°
    cJSON* th_item = cJSON_GetObjectItemCaseSensitive(body, "align_threshold_deg");
    if (th_item != nullptr) {
        if (!cJSON_IsNumber(th_item)) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request", "align_threshold_deg 必须为数字");
        }
        float deg = static_cast<float>(th_item->valuedouble);
        if (deg < motor_logic::kMinAlignThresholdDeg || deg > motor_logic::kMaxAlignThresholdDeg) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request", "align_threshold_deg 必须在 0.05..2.0 之间");
        }
        StepperMotor::GetInstance().SetAlignThresholdDeg(deg);
        AdminAuth::GetInstance().Log(GetPeerIp(req), "motor/align",
                                     "deg=" + std::to_string(deg), true);
        // 只传阈值时不旋转，直接返回当前阈值
        if (cJSON_GetObjectItemCaseSensitive(body, "angle") == nullptr) {
            cJSON_Delete(body);
            cJSON* root = MakeOk("align threshold updated");
            cJSON_AddNumberToObject(root, "align_threshold_deg",
                                    StepperMotor::GetInstance().GetAlignThresholdDeg());
            return SendJson(req, root);
        }
    }

    const char* axis = GetJsonString(body, "axis", "h");
    int angle = GetJsonInt(body, "angle", 90);
    int dir = GetJsonInt(body, "direction", 1);
    int speed = GetJsonInt(body, "speed", 5);

    StepperMotor::Axis a = StepperMotor::Axis::Horizontal;
    if      (std::strcmp(axis, "v") == 0 || std::strcmp(axis, "vertical") == 0)   a = StepperMotor::Axis::Vertical;
    else if (std::strcmp(axis, "b") == 0 || std::strcmp(axis, "both") == 0)       a = StepperMotor::Axis::Both;

    if (speed >= 1 && speed <= 15) StepperMotor::GetInstance().SetSpeed(static_cast<uint8_t>(speed));
    bool ok = StepperMotor::GetInstance().RotateAxis(a, angle,
                  dir < 0 ? StepperMotor::DIR_NEG : StepperMotor::DIR_POS);
    cJSON_Delete(body);

    AdminAuth::GetInstance().Log(GetPeerIp(req), "motor",
        std::string("axis=") + axis + " angle=" + std::to_string(angle), ok);
    if (!ok) return SendError(req, "motor busy or invalid angle");
    return SendJson(req, MakeOk("motor rotating"));
}

// ============================================================================
// POST /api/motor/stop —— 停止电机
// ============================================================================
esp_err_t HandleMotorStop(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req);
    const char* axis = (body != nullptr) ? GetJsonString(body, "axis", "b") : "b";
    StepperMotor::Axis a = StepperMotor::Axis::Both;
    if      (std::strcmp(axis, "h") == 0 || std::strcmp(axis, "horizontal") == 0) a = StepperMotor::Axis::Horizontal;
    else if (std::strcmp(axis, "v") == 0 || std::strcmp(axis, "vertical") == 0)   a = StepperMotor::Axis::Vertical;
    if (body != nullptr) cJSON_Delete(body);

    StepperMotor::GetInstance().StopMotor(a);
    AdminAuth::GetInstance().Log(GetPeerIp(req), "motor/stop",
                                 std::string("axis=") + axis, true);
    return SendJson(req, MakeOk("motor stopped"));
}

// ============================================================================
// GET /api/skyeye —— 天眼推流完整状态（含五档清晰度列表与当前档位）
// ============================================================================
esp_err_t HandleSkyEyeGet(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;
    auto& stream = SkyEyeStreamServer::GetInstance();
    cJSON* root = cJSON_Parse(stream.BuildStatusJson().c_str());
    if (root == nullptr) return SendError(req, "skyeye status unavailable");
    cJSON* presets = cJSON_Parse(skyeye_presets::ListJson().c_str());
    cJSON_AddItemToObject(root, "presets", presets != nullptr ? presets : cJSON_CreateArray());
    return SendJson(req, root);
}

// ============================================================================
// POST /api/skyeye —— 天眼开关 / 清晰度切换
// body: { start: true|false } 和/或 { preset: "hd" | 3 }
// ============================================================================
esp_err_t HandleSkyEye(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");
    auto& stream = SkyEyeStreamServer::GetInstance();
    const std::string peer = GetPeerIp(req);

    // 1) 清晰度档位（可单独调用，也可与 start 同时传：先切档再启动）
    cJSON* p_item = cJSON_GetObjectItemCaseSensitive(body, "preset");
    const bool has_preset = (p_item != nullptr);
    if (p_item != nullptr) {
        int preset_id = -1;
        bool valid = false;
        if (cJSON_IsString(p_item) && p_item->valuestring != nullptr) {
            valid = skyeye_presets::Parse(p_item->valuestring, preset_id);
        } else if (cJSON_IsNumber(p_item)) {
            preset_id = p_item->valueint;
            valid = skyeye_presets::IsValid(preset_id);
        }
        if (!valid) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request",
                                   "preset 必须为 fast/smooth/follow/hd/ultra 或 0..4");
        }
        esp_err_t err = stream.SetQualityPreset(preset_id);
        AdminAuth::GetInstance().Log(peer, "skyeye/quality",
                                     std::string(skyeye_presets::Key(preset_id)) +
                                     "#" + std::to_string(preset_id), err == ESP_OK);
        if (err != ESP_OK) {
            cJSON_Delete(body);
            return SendError(req, "quality preset apply failed");
        }
    }

    // 2) 启停（可选）
    bool has_start = false;
    bool start = false;
    cJSON* s_item = cJSON_GetObjectItemCaseSensitive(body, "start");
    if (cJSON_IsBool(s_item)) {
        has_start = true;
        start = cJSON_IsTrue(s_item);
    } else if (cJSON_IsNumber(s_item)) {
        has_start = true;
        start = s_item->valueint != 0;
    }
    cJSON_Delete(body);

    if (!has_preset && !has_start) {
        return SendStatusError(req, "400 Bad Request", "缺少 start 或 preset");
    }
    bool ok = true;
    if (has_start) {
        ok = SetSkyEyeRunning(start);
        AdminAuth::GetInstance().Log(peer, "skyeye", start ? "start" : "stop", ok);
        if (!ok) {
            return SendError(req, start
                ? "skyeye start failed: camera unavailable or port 80 busy"
                : "skyeye stop failed: stream clients still connected or service error");
        }
    }
    cJSON* root = cJSON_Parse(stream.BuildStatusJson().c_str());
    if (root == nullptr) return SendError(req, "skyeye status unavailable");
    cJSON_AddStringToObject(root, "message",
        has_start ? (start ? "skyeye started" : "skyeye stopped") : "quality changed");
    return SendJson(req, root);
}

// ============================================================================
// GET / POST /api/face-follow —— 人脸跟随服务状态与参数
// ----------------------------------------------------------------------------
// GET 返回 FaceFollow::BuildStatusJson()（running/client_connected/has_face/参数等）
// POST body 可组合：
//   { start: true|false }           启动/停止服务
//   { reset: true }                 恢复默认参数
//   { kp, ki, kd, deadzone, max_rate_dps, max_step_deg, limit_pan_deg,
//     limit_tilt_deg, lost_frames, preview_fps, tilt_enabled, mirror } 部分更新
// ============================================================================
esp_err_t HandleFaceFollowGet(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;
    cJSON* root = cJSON_Parse(FaceFollow::GetInstance().BuildStatusJson().c_str());
    if (root == nullptr) return SendError(req, "face follow status unavailable");
    return SendJson(req, root);
}

esp_err_t HandleFaceFollowPost(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");
    auto& ff = FaceFollow::GetInstance();
    const std::string peer = GetPeerIp(req);

    bool ok = true;
    std::string msg;

    // 1) 参数：reset 或逐字段更新（只覆盖请求里出现的字段）
    auto p = ff.GetParams();
    bool params_changed = false;
    cJSON* reset_item = cJSON_GetObjectItemCaseSensitive(body, "reset");
    if (cJSON_IsTrue(reset_item) || (cJSON_IsNumber(reset_item) && reset_item->valueint != 0)) {
        p = face_follow_logic::Defaults();
        params_changed = true;
    }
    auto take_f = [&](const char* key, float& dst) {
        cJSON* it = cJSON_GetObjectItemCaseSensitive(body, key);
        if (cJSON_IsNumber(it)) { dst = static_cast<float>(it->valuedouble); params_changed = true; }
    };
    take_f("kp", p.kp);
    take_f("ki", p.ki);
    take_f("kd", p.kd);
    take_f("deadzone", p.deadzone);
    take_f("max_rate_dps", p.max_rate_dps);
    take_f("max_step_deg", p.max_step_deg);
    take_f("limit_pan_deg", p.limit_pan_deg);
    take_f("limit_tilt_deg", p.limit_tilt_deg);
    cJSON* lf = cJSON_GetObjectItemCaseSensitive(body, "lost_frames");
    if (cJSON_IsNumber(lf)) { p.lost_frames = lf->valueint; params_changed = true; }
    cJSON* pf = cJSON_GetObjectItemCaseSensitive(body, "preview_fps");
    if (cJSON_IsNumber(pf)) { p.preview_fps = pf->valueint; params_changed = true; }
    cJSON* tilt = cJSON_GetObjectItemCaseSensitive(body, "tilt_enabled");
    if (cJSON_IsBool(tilt)) { p.tilt_enabled = cJSON_IsTrue(tilt); params_changed = true; }
    else if (cJSON_IsNumber(tilt)) { p.tilt_enabled = tilt->valueint != 0; params_changed = true; }
    cJSON* mirror = cJSON_GetObjectItemCaseSensitive(body, "mirror");
    if (cJSON_IsBool(mirror)) { p.mirror = cJSON_IsTrue(mirror); params_changed = true; }
    else if (cJSON_IsNumber(mirror)) { p.mirror = mirror->valueint != 0; params_changed = true; }
    if (params_changed) {
        ok = ff.SetParams(p);
        if (ok) msg = "params saved";
    }

    // 2) 启停
    bool has_start = false;
    bool start = false;
    cJSON* s_item = cJSON_GetObjectItemCaseSensitive(body, "start");
    if (cJSON_IsBool(s_item)) { has_start = true; start = cJSON_IsTrue(s_item); }
    else if (cJSON_IsNumber(s_item)) { has_start = true; start = s_item->valueint != 0; }
    cJSON_Delete(body);

    if (has_start) {
        if (start) {
            esp_err_t err = ff.Start(nullptr);
            if (err != ESP_OK) {
                AdminAuth::GetInstance().Log(peer, "face_follow", "start failed", false);
                if (err == ESP_ERR_INVALID_STATE) {
                    return SendStatusError(req, "409 Conflict",
                        "camera busy: skyeye / person track / other exclusive action running");
                }
                return SendError(req, err == ESP_ERR_INVALID_ARG
                    ? "camera unavailable" : "face follow start failed");
            }
            msg = "started";
        } else {
            ff.Stop();
            msg = "stopped";
        }
        ok = true;
        AdminAuth::GetInstance().Log(peer, "face_follow", start ? "start" : "stop", ok);
    } else if (params_changed) {
        AdminAuth::GetInstance().Log(peer, "face_follow", "params", ok);
    } else {
        return SendStatusError(req, "400 Bad Request", "缺少 start 或参数字段");
    }
    if (!ok) return SendError(req, "face follow param save failed");

    cJSON* root = cJSON_Parse(ff.BuildStatusJson().c_str());
    if (root == nullptr) return SendError(req, "face follow status unavailable");
    cJSON_AddStringToObject(root, "message", msg.c_str());
    return SendJson(req, root);
}

// ============================================================================
// POST /api/reboot —— 重启
// ============================================================================
esp_err_t HandleReboot(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    AdminAuth::GetInstance().Log(GetPeerIp(req), "reboot", "requested", true);
    cJSON* root = MakeOk("rebooting");
    SendJson(req, root);
    // 延迟重启，先让 HTTP 响应发出去
    Application::GetInstance().Schedule([]() {
        esp_restart();
    });
    return ESP_OK;
}

// ============================================================================
// POST /api/factory/reset —— 恢复出厂设置
// body: { "confirm": "FACTORY" }
// 只清 MOSS 自定义配置；刻意保留 factory（出厂硬件信息）、sys_activation（云端绑定）、
// sys_pwd（运动控制密码）与框架的 WiFi 凭据，避免恢复后掉线/脱绑/需要重新配网。
// 清理后延迟重启，让各模块重新载入默认值；后台口令随之回到 moss-550w。
// ============================================================================
esp_err_t HandleFactoryReset(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");
    // 二次确认：必须显式带 FACTORY，防误触或跨站误调用
    const char* confirm = GetJsonString(body, "confirm", "");
    bool confirmed = std::strcmp(confirm, "FACTORY") == 0;
    cJSON_Delete(body);
    if (!confirmed) return SendError(req, "confirmation required: FACTORY");

    // 白名单：仅 MOSS 自己引入的配置命名空间
    static const char* const kResetNamespaces[] = {
        "admin",       // 后台口令 / 只读 / 仅局域网限制
        "moss_ww",     // 唤醒词
        "moss_cam",    // 相机分辨率 / 帧率 / 画质
        "moss_motor",  // 电机速度 / 姿态预设 / 基准角
        "moss_time",   // 时区 / NTP 服务器 / 自动校时
        "moss_mqtt",   // MQTT Broker 与 Discovery 设置
        "moss_disp",   // OLED 显示方向与熄屏
        "moss_sw",     // 屏幕 + 灯光总开关状态
        "moss_face",   // 人脸跟随参数（恢复出厂回到默认跟随参数）
    };
    constexpr int kNsCount = sizeof(kResetNamespaces) / sizeof(kResetNamespaces[0]);

    int failed = 0;
    for (const char* ns : kResetNamespaces) {
        nvs_handle_t h;
        esp_err_t err = nvs_open(ns, NVS_READWRITE, &h);
        if (err != ESP_OK) { ++failed; continue; }
        // IDF v6 没有 nvs_erase_namespace；nvs_erase_all 即清空当前 namespace 的全部键值
        err = nvs_erase_all(h);
        if (err == ESP_OK) err = nvs_commit(h);
        if (err != ESP_OK) ++failed;
        nvs_close(h);
    }

    AdminAuth::GetInstance().Log(GetPeerIp(req), "factory_reset", "requested", failed == 0);
    char msg[96];
    snprintf(msg, sizeof(msg), "factory reset: %d/%d namespaces cleared%s",
             kNsCount - failed, kNsCount, failed ? " (with errors)" : "");
    cJSON* root = MakeOk(msg);
    cJSON_AddNumberToObject(root, "erase_failed", failed);
    SendJson(req, root);
    // 延迟重启，先让 HTTP 响应发出去（与 /api/reboot 一致）
    Application::GetInstance().Schedule([]() { esp_restart(); });
    return ESP_OK;
}

// ============================================================================
// POST /api/login —— 管理员口令登录，返回会话 token 并下发 HttpOnly Cookie
// body: { "password": "..." }
// ============================================================================
esp_err_t HandleLogin(httpd_req_t* req) {
    auto& auth = AdminAuth::GetInstance();
    if (!IsLanAllowed(req)) {
        return SendStatusError(req, "403 Forbidden", "source IP not allowed (LAN only)");
    }
    const std::string ip = GetPeerIp(req);
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");
    std::string pwd = GetJsonString(body, "password", "");
    cJSON_Delete(body);

    if (!auth.CheckPassword(pwd)) {
        auth.Log(ip, "login", "bad password", false);
        return SendStatusError(req, "401 Unauthorized", "invalid password");
    }
    const std::string token = auth.IssueToken();
    auth.Log(ip, "login", "success", true);

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "token", token.c_str());
    cJSON_AddNumberToObject(root, "ttl_s", 1800);
    char cookie[96];
    snprintf(cookie, sizeof(cookie), "moss_token=%s; Path=/; HttpOnly; SameSite=Strict",
             token.c_str());
    httpd_resp_set_hdr(req, "Set-Cookie", cookie);
    return SendJson(req, root);
}

// ============================================================================
// POST /api/logout —— 注销当前会话令牌
// ============================================================================
esp_err_t HandleLogout(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;
    auto& auth = AdminAuth::GetInstance();
    auth.RevokeToken(GetRequestToken(req));
    auth.Log(GetPeerIp(req), "logout", "ok", true);
    httpd_resp_set_hdr(req, "Set-Cookie",
                       "moss_token=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0");
    return SendJson(req, MakeOk("logged out"));
}

// ============================================================================
// GET /api/security —— 安全设置（只读模式 / 仅局域网 / 活跃会话数）
// ============================================================================
esp_err_t HandleSecurityGet(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;
    cJSON* root = cJSON_Parse(AdminAuth::GetInstance().SettingsToJson().c_str());
    if (root == nullptr) return SendError(req, "settings unavailable");
    return SendJson(req, root);
}

// POST /api/security —— 修改只读模式 / 仅局域网开关
// body: { "read_only": bool, "lan_only": bool }（字段可选）
esp_err_t HandleSecurityPost(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");
    auto& auth = AdminAuth::GetInstance();
    bool changed = false;
    cJSON* ro = cJSON_GetObjectItemCaseSensitive(body, "read_only");
    if (cJSON_IsBool(ro)) { auth.SetReadOnly(cJSON_IsTrue(ro)); changed = true; }
    cJSON* lo = cJSON_GetObjectItemCaseSensitive(body, "lan_only");
    if (cJSON_IsBool(lo)) { auth.SetLanOnly(cJSON_IsTrue(lo)); changed = true; }
    cJSON_Delete(body);

    auth.Log(GetPeerIp(req), "security", changed ? "updated" : "no change", changed);
    cJSON* root = cJSON_Parse(auth.SettingsToJson().c_str());
    if (root == nullptr) return SendError(req, "settings unavailable");
    return SendJson(req, root);
}

// ============================================================================
// POST /api/password —— 修改管理员口令（body: { old, new }）
// ============================================================================
esp_err_t HandlePasswordPost(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");
    std::string old_pwd = GetJsonString(body, "old", "");
    std::string new_pwd = GetJsonString(body, "new", "");
    cJSON_Delete(body);

    auto& auth = AdminAuth::GetInstance();
    const std::string ip = GetPeerIp(req);
    if (!auth.ChangePassword(old_pwd, new_pwd)) {
        auth.Log(ip, "password", "change failed", false);
        return SendStatusError(req, "400 Bad Request",
                               "old password wrong or new password too short (>=4)");
    }
    auth.Log(ip, "password", "changed", true);
    return SendJson(req, MakeOk("password changed"));
}

// ============================================================================
// GET /api/logs —— 操作日志 + MCP 工具调用日志
// ============================================================================
esp_err_t HandleLogsGet(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON* logs = cJSON_Parse(AdminAuth::GetInstance().LogsToJson().c_str());
    cJSON_AddItemToObject(root, "logs", logs != nullptr ? logs : cJSON_CreateArray());
    cJSON* mcp = cJSON_Parse(McpLogToJson().c_str());
    cJSON_AddItemToObject(root, "mcp", mcp != nullptr ? mcp : cJSON_CreateArray());
    return SendJson(req, root);
}

// ============================================================================
// GET /api/runtime-log —— 设备运行日志（捕获的 esp_log 串口输出）
// 查询参数（均可选）：
//   since=<seq>  只返回序号大于该值的条目（增量轮询，前端据此避免重复渲染）
//   limit=<n>    最多返回条数（防响应过大，默认返回全部缓冲）
//   level=<n>    最低级别 0=V 1=D 2=I 3=W 4=E（不传返回全部）
// 返回：{"ok":true,"entries":[...],"count":已缓冲总数,"latest":最新seq,"dropped":丢弃数}
// ============================================================================
esp_err_t HandleRuntimeLogGet(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;

    int since = 0, limit = 0, level = -1;
    char query[128] = {};
    char val[32] = {};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        if (httpd_query_key_value(query, "since", val, sizeof(val)) == ESP_OK) {
            since = std::atoi(val);
        }
        val[0] = '\0';
        if (httpd_query_key_value(query, "limit", val, sizeof(val)) == ESP_OK) {
            limit = std::atoi(val);
        }
        val[0] = '\0';
        if (httpd_query_key_value(query, "level", val, sizeof(val)) == ESP_OK) {
            level = std::atoi(val);
        }
    }

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON* entries = cJSON_Parse(RuntimeLogToJson(since, limit, level).c_str());
    cJSON_AddItemToObject(root, "entries", entries != nullptr ? entries : cJSON_CreateArray());
    cJSON_AddNumberToObject(root, "count", RuntimeLogCount());
    cJSON_AddNumberToObject(root, "latest", RuntimeLogLatestSeq());
    return SendJson(req, root);
}

// ============================================================================
// DELETE /api/runtime-log —— 清空运行日志缓冲（只读模式下拒绝）
// ============================================================================
esp_err_t HandleRuntimeLogDelete(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    RuntimeLogClear();
    return SendJson(req, MakeOk("runtime log cleared"));
}

// ============================================================================
// GET /api/config/export —— 导出可持久化配置
// ============================================================================
esp_err_t HandleConfigExport(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;
    auto& wake = WakeWordConfig::GetInstance();
    auto& auth = AdminAuth::GetInstance();

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);

    cJSON* ww = cJSON_CreateObject();
    cJSON_AddStringToObject(ww, "pinyin", wake.GetPinyin().c_str());
    cJSON_AddStringToObject(ww, "display", wake.GetDisplay().c_str());
    cJSON_AddNumberToObject(ww, "threshold", wake.GetThreshold());
    cJSON_AddItemToObject(root, "wakeword", ww);

    cJSON* cam = cJSON_Parse(CameraConfig::GetInstance().ToJson().c_str());
    if (cam != nullptr) cJSON_AddItemToObject(root, "camera", cam);

    cJSON* mot = cJSON_CreateObject();
    cJSON_AddNumberToObject(mot, "rpm", StepperMotor::GetInstance().GetSpeed());
    cJSON_AddItemToObject(root, "motor", mot);

    cJSON* led = cJSON_CreateObject();
    cJSON_AddNumberToObject(led, "red_breath_level",
                            MossLedStrip::GetInstance().GetRedBreathLevel());
    cJSON_AddNumberToObject(led, "brightness",
                            MossLedStrip::GetInstance().GetBrightness());
    cJSON_AddItemToObject(root, "led", led);

    cJSON* sec = cJSON_CreateObject();
    cJSON_AddBoolToObject(sec, "read_only", auth.IsReadOnly());
    cJSON_AddBoolToObject(sec, "lan_only", auth.IsLanOnly());
    cJSON_AddItemToObject(root, "security", sec);

    cJSON* ota = cJSON_CreateObject();
    cJSON_AddStringToObject(ota, "channel", OTA_CHANNEL_NAME);
    cJSON_AddStringToObject(ota, "board", ESP550W_BOARD_TYPE);
    cJSON_AddItemToObject(root, "ota", ota);

    return SendJson(req, root);
}

// ============================================================================
// POST /api/config/import —— 导入配置（字段缺失则保持原值）
// ============================================================================
esp_err_t HandleConfigImport(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");
    auto& auth = AdminAuth::GetInstance();
    const std::string ip = GetPeerIp(req);

    cJSON* ww = cJSON_GetObjectItemCaseSensitive(body, "wakeword");
    if (cJSON_IsObject(ww)) {
        const char* pinyin = GetJsonString(ww, "pinyin", "");
        const char* display = GetJsonString(ww, "display", "");
        int threshold = GetJsonInt(ww, "threshold", WakeWordConfig::DefaultThreshold());
        bool applied = false;
        if (pinyin[0] != '\0') {
            WakeWordConfig::GetInstance().SaveAndApply(pinyin, display, threshold, applied);
        }
    }

    cJSON* cam = cJSON_GetObjectItemCaseSensitive(body, "camera");
    if (cJSON_IsObject(cam)) {
        camera_limits::Settings s = CameraConfig::GetInstance().Get();
        const char* res = GetJsonString(cam, "resolution", "");
        int parsed = 0;
        if (res[0] != '\0' && camera_limits::ParseResolutionName(res, parsed)) {
            s.resolution = parsed;
        }
        if (cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(cam, "fps"))) {
            s.fps = GetJsonInt(cam, "fps", s.fps);
        }
        if (cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(cam, "quality"))) {
            s.quality = GetJsonInt(cam, "quality", s.quality);
        }
        CameraConfig::GetInstance().Update(s);
        CameraConfig::GetInstance().ApplyToCurrent();
    }

    cJSON* mot = cJSON_GetObjectItemCaseSensitive(body, "motor");
    if (cJSON_IsObject(mot) &&
        cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(mot, "rpm"))) {
        StepperMotor::GetInstance().SetSpeed(
            static_cast<uint8_t>(GetJsonInt(mot, "rpm", 5)));
    }

    cJSON* led = cJSON_GetObjectItemCaseSensitive(body, "led");
    if (cJSON_IsObject(led)) {
        if (cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(led, "red_breath_level"))) {
            int level = GetJsonInt(led, "red_breath_level", 0);
            if (level >= 0 && level <= 2) MossLedStrip::GetInstance().SetRedBreathLevel(level);
        }
        if (cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(led, "brightness"))) {
            int b = GetJsonInt(led, "brightness", 255);
            if (b < 0) b = 0;
            if (b > 255) b = 255;
            MossLedStrip::GetInstance().SetBrightness(static_cast<uint8_t>(b));
        }
    }

    cJSON* sec = cJSON_GetObjectItemCaseSensitive(body, "security");
    if (cJSON_IsObject(sec)) {
        cJSON* ro = cJSON_GetObjectItemCaseSensitive(sec, "read_only");
        if (cJSON_IsBool(ro)) auth.SetReadOnly(cJSON_IsTrue(ro));
        cJSON* lo = cJSON_GetObjectItemCaseSensitive(sec, "lan_only");
        if (cJSON_IsBool(lo)) auth.SetLanOnly(cJSON_IsTrue(lo));
    }

    cJSON_Delete(body);
    auth.Log(ip, "config-import", "applied", true);
    return SendJson(req, MakeOk("config imported"));
}

// ============================================================================
// GET /api/camera —— 查询摄像头可配置参数
// POST /api/camera —— 修改分辨率/帧率/画质（body: { resolution, fps, quality }）
// ============================================================================
esp_err_t HandleCameraGet(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;
    cJSON* root = cJSON_Parse(CameraConfig::GetInstance().ToJson().c_str());
    if (root == nullptr) return SendError(req, "camera config unavailable");
    cJSON_AddBoolToObject(root, "ok", true);
    return SendJson(req, root);
}

esp_err_t HandleCameraPost(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");

    camera_limits::Settings s = CameraConfig::GetInstance().Get();
    const char* res = GetJsonString(body, "resolution", "");
    if (res[0] != '\0') {
        int parsed = 0;
        if (!camera_limits::ParseResolutionName(res, parsed)) {
            cJSON_Delete(body);
            return SendError(req, "invalid resolution (qvga/vga/svga/hd)");
        }
        s.resolution = parsed;
    }
    if (cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(body, "fps"))) {
        s.fps = GetJsonInt(body, "fps", s.fps);
    }
    if (cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(body, "quality"))) {
        s.quality = GetJsonInt(body, "quality", s.quality);
    }
    cJSON_Delete(body);

    s = camera_limits::Clamp(s);
    CameraConfig::GetInstance().Update(s);
    bool applied = CameraConfig::GetInstance().ApplyToCurrent();
    AdminAuth::GetInstance().Log(GetPeerIp(req), "camera",
                                 CameraConfig::GetInstance().ToJson(), true);

    cJSON* root = cJSON_Parse(CameraConfig::GetInstance().ToJson().c_str());
    if (root == nullptr) return SendError(req, "camera config unavailable");
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "applied", applied);
    return SendJson(req, root);
}

// ============================================================================
// GET / POST /api/time —— 时间校准与时区设置
// ----------------------------------------------------------------------------
// GET 返回：synced / epoch（UTC 秒）/ local_time / tz_offset_min / ntp_server / auto_sync
// POST 可部分更新：{ tz_offset_min?, ntp_server?, auto_sync?, sync_now? }
//   tz_offset_min  -720..840（分），如 480 = UTC+8
//   ntp_server     1..63 字符主机名/IP（字母数字 . - _）
//   auto_sync      true/false，联网自动 SNTP
//   sync_now       true 时立即发起一次 SNTP 同步（不受 auto_sync 限制）
// ============================================================================
cJSON* BuildTimeJson() {
    auto& ts = TimeSync::GetInstance();
    const TimeSync::Config cfg = ts.GetConfig();
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "synced", ts.IsSynced());
    cJSON_AddNumberToObject(root, "epoch", static_cast<double>(time(nullptr)));
    cJSON_AddStringToObject(root, "local_time", ts.GetLocalTimeString().c_str());
    cJSON_AddNumberToObject(root, "tz_offset_min", cfg.tz_offset_min);
    cJSON_AddStringToObject(root, "ntp_server", cfg.ntp_server.c_str());
    cJSON_AddBoolToObject(root, "auto_sync", cfg.auto_sync);
    return root;
}

esp_err_t HandleTimeGet(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;
    return SendJson(req, BuildTimeJson());
}

esp_err_t HandleTimePost(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");

    bool has_tz = false, has_ntp = false, has_auto = false, sync_now = false;
    int tz = 0;
    std::string ntp;
    bool auto_sync = true;

    cJSON* tz_item = cJSON_GetObjectItemCaseSensitive(body, "tz_offset_min");
    if (tz_item != nullptr) {
        if (!cJSON_IsNumber(tz_item) || !time_logic::IsValidTzOffset(tz_item->valueint)) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request", "tz_offset_min 必须在 -720..840 之间");
        }
        has_tz = true;
        tz = tz_item->valueint;
    }
    cJSON* ntp_item = cJSON_GetObjectItemCaseSensitive(body, "ntp_server");
    if (ntp_item != nullptr) {
        if (!cJSON_IsString(ntp_item) || ntp_item->valuestring == nullptr ||
            !time_logic::IsValidNtpServer(ntp_item->valuestring)) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request",
                                   "ntp_server 格式无效：仅允许主机名/IP（字母数字 . - _）");
        }
        has_ntp = true;
        ntp = ntp_item->valuestring;
    }
    cJSON* auto_item = cJSON_GetObjectItemCaseSensitive(body, "auto_sync");
    if (auto_item != nullptr) {
        if (!cJSON_IsBool(auto_item)) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request", "auto_sync 必须为布尔值");
        }
        has_auto = true;
        auto_sync = cJSON_IsTrue(auto_item);
    }
    cJSON* sync_item = cJSON_GetObjectItemCaseSensitive(body, "sync_now");
    if (sync_item != nullptr && cJSON_IsBool(sync_item)) sync_now = cJSON_IsTrue(sync_item);
    cJSON_Delete(body);

    esp_err_t err = TimeSync::GetInstance().UpdateConfig(has_tz, tz, has_ntp, ntp, has_auto, auto_sync);
    if (err == ESP_ERR_INVALID_ARG) {
        return SendStatusError(req, "400 Bad Request", "时间参数无效");
    }
    if (sync_now) TimeSync::GetInstance().RequestSync();
    if (err != ESP_OK) {
        return SendStatusError(req, "500 Internal Server Error", "时间配置已生效但保存失败");
    }
    AdminAuth::GetInstance().Log(GetPeerIp(req), "time",
                                 std::string("tz=") + std::to_string(tz) +
                                 (sync_now ? " sync_now=1" : ""), true);
    cJSON* root = BuildTimeJson();
    cJSON_AddStringToObject(root, "message", sync_now ? "已请求立即校准" : "时间设置已应用");
    return SendJson(req, root);
}

// ============================================================================
// GET / POST /api/display —— OLED 方向、无操作熄屏时长与屏幕+灯光总开关
// ----------------------------------------------------------------------------
// GET 返回：oled / orientation（0 竖屏 1 横屏 2 竖屏翻转 180° 3 横屏翻转 180°）
//           orientation_name / orientation_label / portrait / idle_timeout_sec /
//           screen_on / master_on（总开关）
// POST 可部分更新：{ orientation?: 0..3, idle_timeout_sec?: 0 或 5..3600,
//                   master_on?: bool（屏幕 + 全部灯光总开关） }
// 注意：master_on 不依赖 OLED，同样可单独控制灯光；方向/熄屏在 OLED 不可用时返回 503。
// ============================================================================
cJSON* BuildDisplayJson() {
    MossOledDisplay* oled = MossOledDisplay::GetActive();
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "oled", oled != nullptr);
    const int orient = oled != nullptr ? oled->GetOrientation() : display_logic::kDefaultOrientation;
    cJSON_AddNumberToObject(root, "orientation", orient);
    cJSON_AddStringToObject(root, "orientation_name", display_logic::OrientationName(orient));
    cJSON_AddStringToObject(root, "orientation_label", display_logic::OrientationLabel(orient));
    cJSON_AddBoolToObject(root, "portrait", display_logic::IsPortrait(orient));
    if (oled != nullptr) {
        cJSON_AddNumberToObject(root, "idle_timeout_sec", oled->GetIdleTimeoutSec());
        cJSON_AddBoolToObject(root, "screen_on", oled->IsScreenOn());
    } else {
        cJSON_AddNumberToObject(root, "idle_timeout_sec", display_logic::kDefaultIdleSec);
        cJSON_AddBoolToObject(root, "screen_on", false);
    }
    cJSON_AddBoolToObject(root, "master_on", DeviceSwitches::GetInstance().IsEnabled());
    return root;
}

esp_err_t HandleDisplayGet(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;
    return SendJson(req, BuildDisplayJson());
}

esp_err_t HandleDisplayPost(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");

    bool has_orient = false, has_idle = false, has_master = false;
    int orient = 0, idle = 0;
    bool master = true;
    cJSON* o_item = cJSON_GetObjectItemCaseSensitive(body, "orientation");
    if (o_item != nullptr) {
        if (!cJSON_IsNumber(o_item) || !display_logic::IsValidOrientation(o_item->valueint)) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request", "orientation 必须为 0..3");
        }
        has_orient = true;
        orient = o_item->valueint;
    }
    cJSON* i_item = cJSON_GetObjectItemCaseSensitive(body, "idle_timeout_sec");
    if (i_item != nullptr) {
        if (!cJSON_IsNumber(i_item) || !display_logic::IsValidIdleTimeout(i_item->valueint)) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request", "idle_timeout_sec 必须为 0（常亮）或 5..3600 秒");
        }
        has_idle = true;
        idle = i_item->valueint;
    }
    cJSON* m_item = cJSON_GetObjectItemCaseSensitive(body, "master_on");
    if (m_item != nullptr) {
        if (!cJSON_IsBool(m_item)) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request", "master_on 必须为布尔值");
        }
        has_master = true;
        master = cJSON_IsTrue(m_item);
    }
    cJSON_Delete(body);
    if (!has_orient && !has_idle && !has_master) {
        return SendStatusError(req, "400 Bad Request", "缺少 orientation / idle_timeout_sec / master_on");
    }

    MossOledDisplay* oled = MossOledDisplay::GetActive();
    if ((has_orient || has_idle) && oled == nullptr) {
        return SendStatusError(req, "503 Service Unavailable", "OLED 不可用（初始化失败）");
    }
    if (has_orient) oled->SetOrientation(orient);
    if (has_idle) oled->SetIdleTimeoutSec(idle);
    if (has_master) DeviceSwitches::GetInstance().SetEnabled(master);
    AdminAuth::GetInstance().Log(GetPeerIp(req), "display",
                                 std::string("orient=") + std::to_string(orient) +
                                 " idle=" + std::to_string(idle) +
                                 (has_master ? (master ? " master_on=1" : " master_on=0") : ""), true);
    cJSON* root = BuildDisplayJson();
    cJSON_AddStringToObject(root, "message", has_master && !has_orient && !has_idle
        ? "屏幕与灯光总开关已应用" : "屏幕设置已应用");
    return SendJson(req, root);
}

// ============================================================================
// GET / POST /api/mqtt —— MQTT / Home Assistant 配置
// ----------------------------------------------------------------------------
// GET 返回：enabled/host/port/username/password_set/client_id/resolved_client_id/
//           discovery_prefix/connected/status/last_error/base_topic/entities
// POST 可部分更新：{ enabled?, host?, port?, username?, password?, client_id?, discovery_prefix? }
//   注意：password 字段不返回原文，仅返回 password_set；POST 省略 password 即保持原密码。
// ============================================================================
cJSON* BuildMqttJson() {
    auto& m = MossMqtt::GetInstance();
    const MqttConfig cfg = m.GetConfig();
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "enabled", cfg.enabled);
    cJSON_AddStringToObject(root, "host", cfg.host.c_str());
    cJSON_AddNumberToObject(root, "port", cfg.port);
    cJSON_AddStringToObject(root, "username", cfg.username.c_str());
    cJSON_AddBoolToObject(root, "password_set", !cfg.password.empty());
    cJSON_AddStringToObject(root, "client_id", cfg.client_id.c_str());
    cJSON_AddStringToObject(root, "resolved_client_id", m.GetResolvedClientId().c_str());
    cJSON_AddStringToObject(root, "discovery_prefix", cfg.discovery_prefix.c_str());
    cJSON_AddBoolToObject(root, "connected", m.IsConnected());
    cJSON_AddStringToObject(root, "status", m.GetStatus().c_str());
    cJSON_AddStringToObject(root, "last_error", m.GetLastError().c_str());
    cJSON_AddStringToObject(root, "base_topic", m.GetBaseTopic().c_str());
    cJSON_AddNumberToObject(root, "entities", MossMqtt::kEntityCount);
    return root;
}

esp_err_t HandleMqttGet(httpd_req_t* req) {
    if (!RequireAuth(req, false)) return ESP_OK;
    return SendJson(req, BuildMqttJson());
}

esp_err_t HandleMqttPost(httpd_req_t* req) {
    if (!RequireAuth(req, true)) return ESP_OK;
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");

    MqttConfig cfg = MossMqtt::GetInstance().GetConfig();
    cJSON* item = nullptr;
    if ((item = cJSON_GetObjectItemCaseSensitive(body, "enabled")) != nullptr) {
        if (!cJSON_IsBool(item)) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request", "enabled 必须为布尔值");
        }
        cfg.enabled = cJSON_IsTrue(item);
    }
    if ((item = cJSON_GetObjectItemCaseSensitive(body, "host")) != nullptr) {
        if (!cJSON_IsString(item) || item->valuestring == nullptr) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request", "host 必须为字符串");
        }
        cfg.host = item->valuestring;
    }
    if ((item = cJSON_GetObjectItemCaseSensitive(body, "port")) != nullptr) {
        if (!cJSON_IsNumber(item)) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request", "port 必须为数字");
        }
        cfg.port = item->valueint;
    }
    if ((item = cJSON_GetObjectItemCaseSensitive(body, "username")) != nullptr) {
        if (!cJSON_IsString(item) || item->valuestring == nullptr) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request", "username 必须为字符串");
        }
        cfg.username = item->valuestring;
    }
    if ((item = cJSON_GetObjectItemCaseSensitive(body, "password")) != nullptr) {
        if (!cJSON_IsString(item) || item->valuestring == nullptr) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request", "password 必须为字符串");
        }
        cfg.password = item->valuestring;
    }
    if ((item = cJSON_GetObjectItemCaseSensitive(body, "client_id")) != nullptr) {
        if (!cJSON_IsString(item) || item->valuestring == nullptr) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request", "client_id 必须为字符串");
        }
        cfg.client_id = item->valuestring;
    }
    if ((item = cJSON_GetObjectItemCaseSensitive(body, "discovery_prefix")) != nullptr) {
        if (!cJSON_IsString(item) || item->valuestring == nullptr) {
            cJSON_Delete(body);
            return SendStatusError(req, "400 Bad Request", "discovery_prefix 必须为字符串");
        }
        cfg.discovery_prefix = item->valuestring;
    }
    cJSON_Delete(body);

    std::string err;
    esp_err_t rc = MossMqtt::GetInstance().ApplyConfig(cfg, err);
    if (rc == ESP_ERR_INVALID_ARG) {
        return SendStatusError(req, "400 Bad Request", err.c_str());
    }
    if (rc != ESP_OK) {
        return SendStatusError(req, "500 Internal Server Error", err.c_str());
    }
    AdminAuth::GetInstance().Log(
        GetPeerIp(req), "mqtt",
        std::string("enabled=") + (cfg.enabled ? "1" : "0") + " host=" + cfg.host +
            ":" + std::to_string(cfg.port) + " prefix=" + cfg.discovery_prefix,
        true);
    cJSON* root = BuildMqttJson();
    cJSON_AddStringToObject(root, "message", "MQTT 配置已应用");
    return SendJson(req, root);
}

// ---- URI 注册表 ----
// 只给前 4 个字段（不同 IDF 版本该结构体尾部字段数不同，剩余自动零初始化）
httpd_uri_t kUris[] = {
    // 通配 OPTIONS 放最前：预检请求命中它，其余方法继续匹配具体路由
    { "/*",                HTTP_OPTIONS, HandleOptions,      nullptr },
    { "/",                 HTTP_GET,     HandleRoot,         nullptr },
    { "/api/login",        HTTP_POST,    HandleLogin,        nullptr },
    { "/api/logout",       HTTP_POST,    HandleLogout,       nullptr },
    { "/api/status",       HTTP_GET,     HandleStatus,       nullptr },
    { "/api/time",         HTTP_GET,     HandleTimeGet,      nullptr },
    { "/api/time",         HTTP_POST,    HandleTimePost,     nullptr },
    { "/api/display",      HTTP_GET,     HandleDisplayGet,   nullptr },
    { "/api/display",      HTTP_POST,    HandleDisplayPost,  nullptr },
    { "/api/mqtt",         HTTP_GET,     HandleMqttGet,      nullptr },
    { "/api/mqtt",         HTTP_POST,    HandleMqttPost,     nullptr },
    { "/api/wakeword",     HTTP_GET,     HandleWakeWordGet,  nullptr },
    { "/api/wakeword",     HTTP_POST,    HandleWakeWordPost, nullptr },
    { "/api/track",        HTTP_GET,     HandleTrackGet,     nullptr },
    { "/api/track",        HTTP_POST,    HandleTrackPost,    nullptr },
    { "/api/led",          HTTP_GET,     HandleLedGet,       nullptr },
    { "/api/led",          HTTP_POST,    HandleLed,          nullptr },
    { "/api/led/red",      HTTP_POST,    HandleLedRed,       nullptr },
    { "/api/motor",        HTTP_GET,     HandleMotorGet,     nullptr },
    { "/api/motor",        HTTP_POST,    HandleMotor,        nullptr },
    { "/api/motor/stop",   HTTP_POST,    HandleMotorStop,    nullptr },
    { "/api/skyeye",       HTTP_GET,     HandleSkyEyeGet,    nullptr },
    { "/api/skyeye",       HTTP_POST,    HandleSkyEye,       nullptr },
    { "/api/face-follow",  HTTP_GET,     HandleFaceFollowGet,  nullptr },
    { "/api/face-follow",  HTTP_POST,    HandleFaceFollowPost, nullptr },
    { "/api/reboot",       HTTP_POST,    HandleReboot,       nullptr },
    { "/api/factory/reset", HTTP_POST,   HandleFactoryReset, nullptr },
    { "/api/security",     HTTP_GET,     HandleSecurityGet,  nullptr },
    { "/api/security",     HTTP_POST,    HandleSecurityPost, nullptr },
    { "/api/password",     HTTP_POST,    HandlePasswordPost, nullptr },
    { "/api/logs",         HTTP_GET,     HandleLogsGet,      nullptr },
    { "/api/runtime-log",  HTTP_GET,     HandleRuntimeLogGet,    nullptr },
    { "/api/runtime-log",  HTTP_DELETE,  HandleRuntimeLogDelete, nullptr },
    { "/api/config/export", HTTP_GET,    HandleConfigExport, nullptr },
    { "/api/config/import", HTTP_POST,   HandleConfigImport, nullptr },
    { "/api/camera",       HTTP_GET,     HandleCameraGet,    nullptr },
    { "/api/camera",       HTTP_POST,    HandleCameraPost,   nullptr },
    { "/api/ota/upload",   HTTP_POST,    HandleOtaUpload,    nullptr },
    { "/api/ota/url",      HTTP_POST,    HandleOtaUrl,       nullptr },
    { "/api/ota/status",   HTTP_GET,     HandleOtaStatus,    nullptr },
    { "/api/ota/rollback", HTTP_POST,    HandleOtaRollback,  nullptr },
};

}  // namespace

// ============================================================================
// 单例 / 启动 / 停止
// ============================================================================
AdminServer& AdminServer::GetInstance() {
    static AdminServer instance;
    return instance;
}

// ---------------------------------------------------------------------------
// 启动 HTTP 服务并注册路由
// 配置要点：
//   server_port        = 8080（避开原厂 :80 的配网 portal 与 OTA 上传页）
//   uri_match_fn       = 通配符匹配
//   max_uri_handlers   = 24（当前 23 条，留余量）
//   stack_size         = 6144（cJSON 解析 + 日志需要比默认更大的栈）
// 失败处理：httpd_start 或任一路由注册失败都会 httpd_stop 并原样返回错误码；
//           mDNS 失败仅告警，仍可用 IP 直接访问。
// mDNS：注册 _http._tcp:8080 与主机名 moss-admin，
//       若框架已初始化 mdns（ESP_ERR_INVALID_STATE）则沿用现有实例。
// ---------------------------------------------------------------------------
esp_err_t AdminServer::Start(uint16_t port) {
    if (running_) return ESP_OK;

    // 初始化管理员口令 / 会话 / 只读与来源限制设置（NVS 持久化）
    AdminAuth::GetInstance().Init();

    // 安装运行日志钩子：从此刻起捕获所有 esp_log 输出到环形缓冲，
    // 供后台"日志查看"面板远程读取（钩子内会转发原回调，串口输出不受影响）。
    RuntimeLogInit();

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = port;
    // 控制套接字绑定 127.0.0.1:ctrl_port，每个 httpd 实例必须独占一个端口号。
    // 默认 32768 留给配网组件（wifi_configuration_ap），否则配网时第二个实例会
    // EADDRINUSE 并被其 ESP_ERROR_CHECK 直接 abort。
    config.ctrl_port = ESP_HTTPD_DEF_CTRL_PORT + 1;
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.max_uri_handlers = 40;   // 当前 32 条，留余量
    config.stack_size = 8192;

    httpd_handle_t server = nullptr;
    esp_err_t err = httpd_start(&server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start HTTP server: 0x%x", err);
        return err;
    }
    server_handle_ = server;

    for (auto& uri : kUris) {
        err = httpd_register_uri_handler(server, &uri);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to register %s: 0x%x", uri.uri, err);
            httpd_stop(server);
            server_handle_ = nullptr;
            return err;
        }
    }

#if defined(CONFIG_ESP_550W_HAS_LEGACY_MDNS)
    // mDNS：moss-admin.local（仅当环境提供旧版 mdns 组件时编译）
    err = mdns_init();
    if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
        mdns_hostname_set("moss-admin");
        mdns_instance_name_set("MOSS 550W Admin Console");
        mdns_service_add(nullptr, "_http", "_tcp", port, nullptr, 0);
        ESP_LOGI(TAG, "Admin console at http://moss-admin.local:%u", port);
    } else {
        ESP_LOGW(TAG, "mDNS init failed (0x%x); use device IP directly", err);
    }
#else
    // ESP-IDF v6 无独立 mdns 组件：提示用设备 IP 访问（serial 日志会打印 IP）
    ESP_LOGI(TAG, "Admin console at http://<device-ip>:%u (mDNS unavailable on IDF v6)", port);
#endif

    running_ = true;
    ESP_LOGI(TAG, "Admin server started on port %u", port);
    return ESP_OK;
}

void AdminServer::Stop() {
    if (!running_) return;
    if (server_handle_ != nullptr) {
        httpd_stop(static_cast<httpd_handle_t>(server_handle_));
        server_handle_ = nullptr;
    }
#if defined(CONFIG_ESP_550W_HAS_LEGACY_MDNS)
    mdns_service_remove("_http", "_tcp");
#endif
    running_ = false;
    ESP_LOGI(TAG, "Admin server stopped");
}
