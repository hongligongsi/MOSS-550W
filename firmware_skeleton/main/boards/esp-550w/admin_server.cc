// ============================================================================
// 文件：admin_server.cc
// 模块：设备端后台 HTTP 服务器与 REST API 实现
// 职责：用 esp_http_server 托管内嵌管理页并注册 8 条 REST 路由，用 cJSON 解析/构造报文，lwIP 读取本机 IP，mdns 注册 _http._tcp:8080。
// 依据：从固件提取的 3 个内嵌网页（page1_0x354d2.html 等）证明原厂 :80 已被占用；状态字段取自 Application::GetDeviceState()/IsVoiceDetected() 等框架真实 API。
// 依赖：admin_page.h（生成物）、application.h、power_manager.h、stepper_motor.h、ws2812_led.h、mcp_tools/mcp_skyeye.h、esp_netif.h、esp_system.h。
// 注意：POST body 上限 1KB 防堆压力；httpd_uri_t 只初始化前 4 字段以兼容不同 IDF 版本；重启走 Application::Schedule 延迟执行，确保 HTTP 响应先发出。
// ============================================================================
#include "admin_server.h"
#include "admin_page.h"
#include "config.h"
#include "application.h"
#include "power_manager.h"
#include "stepper_motor.h"
#include "ws2812_led.h"
#include "mcp_tools/mcp_skyeye.h"
#include "skyeye_stream.h"

#include <esp_log.h>
#include <esp_err.h>
#include <esp_http_server.h>
#include <esp_netif.h>
#include <esp_system.h>
#include <esp_chip_info.h>        // 芯片型号 / 核数 / Flash / PSRAM 能力位
#include <esp_idf_version.h>      // ESP-IDF 版本字符串
#include <esp_heap_caps.h>        // 内部 / PSRAM 堆剩余量
#include <esp_wifi.h>             // WiFi RSSI 信号强度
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
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return nullptr;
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
// OPTIONS /* —— 跨域预检（CORS preflight）
// ============================================================================
// 浏览器从电脑上的静态预览页 fetch 真机接口时，POST 带 application/json
// 属于"非简单请求"，会先发 OPTIONS 预检。若设备不响应，POST 会被浏览器拦截。
// 这里对任意路径的 OPTIONS 统一返回允许的头与方法，使静态页可直连真机。
// 安全提示：本后台无鉴权，仅应在可信局域网内使用；生产环境请加 token 校验。
esp_err_t HandleOptions(httpd_req_t* req) {
    httpd_resp_set_status(req, "204 No Content");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "Content-Type");
    httpd_resp_set_hdr(req, "Access-Control-Max-Age", "86400");
    httpd_resp_set_hdr(req, "Content-Length", "0");
    return httpd_resp_send(req, nullptr, 0);
}

// ============================================================================
// GET / —— 管理界面
// ============================================================================
esp_err_t HandleRoot(httpd_req_t* req) {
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
// GET /api/status —— 状态聚合
// ============================================================================
// ---------------------------------------------------------------------------
// GET /api/status —— 状态聚合（前端每 2 秒轮询）
// 返回 JSON 字段：
//   device_state   int   框架 DeviceState 枚举值（前端 STATE_NAMES 映射中文）
//   voice_detected bool  是否检测到人声
//   battery        {level, charging, discharging, mv}
//   ip             string STA 优先、AP 回退的本机 IPv4
//   board          string 固定 "esp-550w"（OTA 通道标识，勿改）
//   motor          {horizontal, vertical, busy}
//   led            {red_breath_level}  0/1/2，天眼红灯等级
//   skyeye         bool  天眼推流是否运行
// 数据来源分散在 Application / PowerManager / StepperMotor /
//          MossLedStrip / mcp_skyeye 五个单例，此处只读不写，无副作用。
// ---------------------------------------------------------------------------
esp_err_t HandleStatus(httpd_req_t* req) {
    cJSON* root = cJSON_CreateObject();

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

    float h = 0, v = 0;
    StepperMotor::GetInstance().GetAngles(h, v);
    cJSON* motor = cJSON_CreateObject();
    cJSON_AddNumberToObject(motor, "horizontal", h);
    cJSON_AddNumberToObject(motor, "vertical", v);
    cJSON_AddBoolToObject(motor, "busy", StepperMotor::GetInstance().IsBusy());
    cJSON_AddItemToObject(root, "motor", motor);

    cJSON* led = cJSON_CreateObject();
    cJSON_AddNumberToObject(led, "red_breath_level", MossLedStrip::GetInstance().GetRedBreathLevel());
    cJSON_AddItemToObject(root, "led", led);

    cJSON_AddBoolToObject(root, "skyeye", IsSkyEyeRunning());
    auto& skyeye = SkyEyeStreamServer::GetInstance();
    cJSON_AddNumberToObject(root, "skyeye_clients", skyeye.GetClientCount());
    std::string skyeye_url = skyeye.GetAccessUrl() + "stream";
    cJSON_AddStringToObject(root, "skyeye_url", skyeye_url.c_str());

    // ---- version：固件 / 硬件 / SDK 版本 ----
    cJSON* ver = cJSON_CreateObject();
    cJSON_AddStringToObject(ver, "firmware", FW_VERSION);              // 复刻固件版本
    cJSON_AddStringToObject(ver, "hardware", ESP550W_HW_VERSION);      // 硬件板型版本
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
// POST /api/led —— 灯效控制
// ============================================================================
// ---------------------------------------------------------------------------
// POST /api/led —— 灯效控制
// body: { effect, color, period }
//   effect  off / solid / blink / breath / rainbow / chase / knightrider / pulse
//   color   "#RRGGBB" 或十进制整数，默认 0x00FFFF（青）
//   period  周期毫秒，默认 1000
// pulse 走一次性 Pulse()，其余走 PlayEffect(..., persistent=true) 常驻瞬态层。
// 注意：天眼红灯覆盖层优先级更高，灯效命令可能被红灯遮住，属原厂设计。
// ---------------------------------------------------------------------------
esp_err_t HandleLed(httpd_req_t* req) {
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");

    const char* effect = GetJsonString(body, "effect", "solid");
    uint32_t color = ParseColor(body, "color", 0x00FFFF);
    uint16_t period = static_cast<uint16_t>(GetJsonInt(body, "period", 1000));

    MossLedEffect e = MossLedEffect::Solid;
    if      (std::strcmp(effect, "off") == 0)        e = MossLedEffect::Off;
    else if (std::strcmp(effect, "blink") == 0)      e = MossLedEffect::Blink;
    else if (std::strcmp(effect, "breath") == 0)     e = MossLedEffect::Breath;
    else if (std::strcmp(effect, "rainbow") == 0)    e = MossLedEffect::Rainbow;
    else if (std::strcmp(effect, "chase") == 0)      e = MossLedEffect::Chase;
    else if (std::strcmp(effect, "knightrider") == 0) e = MossLedEffect::KnightRider;
    else if (std::strcmp(effect, "pulse") == 0) {
        MossLedStrip::GetInstance().Pulse(color, period);
        cJSON_Delete(body);
        return SendJson(req, MakeOk("pulse played"));
    }

    MossLedStrip::GetInstance().PlayEffect(e, color, period, true);
    cJSON_Delete(body);
    return SendJson(req, MakeOk("led effect applied"));
}

// ============================================================================
// POST /api/led/red —— 天眼红色呼吸等级（反编译 FUN_4201b418）
// ============================================================================
esp_err_t HandleLedRed(httpd_req_t* req) {
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");
    int level = GetJsonInt(body, "level", 0);
    if (level < 0 || level > 2) {
        cJSON_Delete(body);
        return SendError(req, "level must be 0/1/2");
    }
    MossLedStrip::GetInstance().SetRedBreathLevel(level);
    cJSON_Delete(body);
    return SendJson(req, MakeOk("red breath level set"));
}

// ============================================================================
// POST /api/motor —— 电机旋转
// ============================================================================
esp_err_t HandleMotor(httpd_req_t* req) {
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");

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

    if (!ok) return SendError(req, "motor busy or invalid angle");
    return SendJson(req, MakeOk("motor rotating"));
}

// ============================================================================
// POST /api/motor/stop —— 停止电机
// ============================================================================
esp_err_t HandleMotorStop(httpd_req_t* req) {
    cJSON* body = ReadJsonBody(req);
    const char* axis = (body != nullptr) ? GetJsonString(body, "axis", "b") : "b";
    StepperMotor::Axis a = StepperMotor::Axis::Both;
    if      (std::strcmp(axis, "h") == 0 || std::strcmp(axis, "horizontal") == 0) a = StepperMotor::Axis::Horizontal;
    else if (std::strcmp(axis, "v") == 0 || std::strcmp(axis, "vertical") == 0)   a = StepperMotor::Axis::Vertical;
    if (body != nullptr) cJSON_Delete(body);

    StepperMotor::GetInstance().StopMotor(a);
    return SendJson(req, MakeOk("motor stopped"));
}

// ============================================================================
// POST /api/skyeye —— 天眼开关（与 MCP 工具共用同一状态与红灯联动）
// ============================================================================
esp_err_t HandleSkyEye(httpd_req_t* req) {
    cJSON* body = ReadJsonBody(req);
    if (body == nullptr) return SendError(req, "invalid JSON");
    bool start = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(body, "start"));
    cJSON_Delete(body);

    if (!SetSkyEyeRunning(start)) {
        return SendError(req, "skyeye start failed: camera unavailable or port 80 busy");
    }
    return SendJson(req, MakeOk(start ? "skyeye started" : "skyeye stopped"));
}

// ============================================================================
// POST /api/reboot —— 重启
// ============================================================================
esp_err_t HandleReboot(httpd_req_t* req) {
    cJSON* root = MakeOk("rebooting");
    SendJson(req, root);
    // 延迟重启，先让 HTTP 响应发出去
    Application::GetInstance().Schedule([]() {
        esp_restart();
    });
    return ESP_OK;
}

// ---- URI 注册表 ----
// 只给前 4 个字段（不同 IDF 版本该结构体尾部字段数不同，剩余自动零初始化）
httpd_uri_t kUris[] = {
    // 通配 OPTIONS 放最前：预检请求命中它，其余方法继续匹配具体路由
    { "/*",              HTTP_OPTIONS, HandleOptions, nullptr },
    { "/",               HTTP_GET,  HandleRoot,      nullptr },
    { "/api/status",     HTTP_GET,  HandleStatus,    nullptr },
    { "/api/led",        HTTP_POST, HandleLed,       nullptr },
    { "/api/led/red",    HTTP_POST, HandleLedRed,    nullptr },
    { "/api/motor",      HTTP_POST, HandleMotor,     nullptr },
    { "/api/motor/stop", HTTP_POST, HandleMotorStop, nullptr },
    { "/api/skyeye",     HTTP_POST, HandleSkyEye,    nullptr },
    { "/api/reboot",     HTTP_POST, HandleReboot,    nullptr },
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
//   max_uri_handlers   = 12（当前 8 条，留余量）
//   stack_size         = 6144（cJSON 解析 + 日志需要比默认更大的栈）
// 失败处理：httpd_start 或任一路由注册失败都会 httpd_stop 并原样返回错误码；
//           mDNS 失败仅告警，仍可用 IP 直接访问。
// mDNS：注册 _http._tcp:8080 与主机名 moss-admin，
//       若框架已初始化 mdns（ESP_ERR_INVALID_STATE）则沿用现有实例。
// ---------------------------------------------------------------------------
esp_err_t AdminServer::Start(uint16_t port) {
    if (running_) return ESP_OK;

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = port;
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.max_uri_handlers = 12;
    config.stack_size = 6144;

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
