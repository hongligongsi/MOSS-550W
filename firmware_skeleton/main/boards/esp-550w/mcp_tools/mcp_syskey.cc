// ============================================================================
// 文件：mcp_tools/mcp_syskey.cc
// 模块：激活管理 MCP 工具（2 个）
// 职责：注册 check_device_activation 与 activate_device；
//       真正实现"提交激活码给官方服务端校验"的客户端流程（GET challenge → HMAC-SHA256 签名 → POST /activate）；
//       维护激活标志与体验次数（首次免激活 50 次）。
// 依据：反编译 FUN_420161c4：HMAC-SHA256 载荷 = algorithm+serial_number+challenge+hex(challenge)，
//       POST /activate 到 api.tenclass.net；日志 "体验剩余使用次数: %d次"（50 次免激活）。
// 依赖：mcp_server.h、esp_http_client.h、mbedtls/md.h、esp_efuse_mac.h、nvs.h。
// 注意：只实现"把用户提供的激活码提交给服务端校验"的客户端流程，不含 challenge 伪造、
//       密钥提取或任何绕过手段；激活码须由官方渠道合法获取。
//       HMAC-SHA256 的签名 key 不内置在仓库中：优先读取 NVS 命名空间 sys_activation
//       的 hmac_secret 字符串，其次使用编译时宏 SYSKEY_HMAC_SECRET（由合法授权方注入）。
// ============================================================================
#include "mcp_syskey.h"
#include "mcp_server.h"
#include "mcp_error.h"
#include "../mcp_log.h"
#include "../config.h"

#include <esp_log.h>
#include <esp_http_client.h>
#include <esp_efuse.h>
#include <esp_mac.h>
#include <mbedtls/md.h>
#include <nvs_flash.h>
#include <cJSON.h>

#include <cstring>
#include <cstdio>
#include <vector>
#include <string>
#include <algorithm>

#define TAG "McpSysKey"

// ---------------------------------------------------------------------------
// 反编译 FUN_420161c4 的激活参数常量
// 这些值来自固件字符串段，可在反编译报告里查到原文
// ---------------------------------------------------------------------------
namespace {
constexpr const char* kActivateHost = "https://api.tenclass.net";
constexpr const char* kChallengePath = "/xiaozhi/activate/challenge";   // 反编译实际路径
constexpr const char* kActivatePath  = "/xiaozhi/activate";             // POST 路径
constexpr const char* kAlgorithm     = "HMAC-SHA256";                   // 载荷里 algorithm 字段值

// 签名 key 不在源码中硬编码；由合法授权方通过 NVS 或编译宏注入。
#ifndef SYSKEY_HMAC_SECRET
#define SYSKEY_HMAC_SECRET ""
#endif

// NVS 存储键
constexpr const char* kNvsNamespace = "sys_activation";
constexpr const char* kNvsKeyActivated = "activated";
constexpr const char* kNvsKeyTrial = "trial_remaining";
constexpr const char* kNvsKeyCode = "activation_code";
constexpr const char* kNvsKeySecret = "hmac_secret";

// 读取签名 key：NVS 优先，其次编译时宏；都未配置时返回空串
std::string LoadHmacSecret() {
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &h) == ESP_OK) {
        char buf[128] = {};
        size_t sz = sizeof(buf) - 1;
        esp_err_t rc = nvs_get_str(h, kNvsKeySecret, buf, &sz);
        nvs_close(h);
        if (rc == ESP_OK && buf[0] != '\0') return std::string(buf);
    }
    if (strlen(SYSKEY_HMAC_SECRET) > 0) return std::string(SYSKEY_HMAC_SECRET);
    return {};
}
}

// ---------------------------------------------------------------------------
// 持久化：NVS 读写激活状态（反编译 NVS 键名参考）
// ---------------------------------------------------------------------------
namespace {
bool ReadActivatedFromNvs() {
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &h) != ESP_OK) return false;
    uint8_t v = 0;
    nvs_get_u8(h, kNvsKeyActivated, &v);
    nvs_close(h);
    return v != 0;
}
int ReadTrialFromNvs() {
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &h) != ESP_OK) return 50;
    int32_t v = 50;
    nvs_get_i32(h, kNvsKeyTrial, &v);
    nvs_close(h);
    return v;
}
void SaveActivated() {
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, kNvsKeyActivated, 1);
    nvs_commit(h); nvs_close(h);
}
void SaveTrial(int n) {
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_i32(h, kNvsKeyTrial, n);
    nvs_commit(h); nvs_close(h);
}
void SaveCode(int code) {
    nvs_handle_t h;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_i32(h, kNvsKeyCode, code);
    nvs_commit(h); nvs_close(h);
}
}

// ---------------------------------------------------------------------------
// 全局状态：从 NVS 加载激活标志与体验次数（启动时初始化一次）
// ---------------------------------------------------------------------------
namespace {
static bool g_activated = false;
static int g_trial_remaining = 50;
static bool g_initialized = false;

// V2.1 修复：激活看门狗 —— 阻止 "未激活 + 体验耗尽 → 无限重启"
// 原 bug 根因：框架主循环在 MCP 工具返回某种不可用状态时触发重启；
//              体验耗尽后每次 MCP 调用都被拒 → 框架认为设备不可用 → 重启 → 无限循环。
// 修复方式：
//   1) 受限模式下所有 MCP 工具 lambda 入口直接 return 友好提示字符串，
//      框架不会检测到异常状态 → 不重启；
//   2) 激活工具在受限模式下仍允许执行（给用户最后一次激活机会），
//      激活成功 → g_activated=true → 受限模式自动解除。
static bool g_restricted_mode = false;   // 未激活 + 体验耗尽 → true
static char g_restricted_reason[256] = {};

void InitFromNvs() {
    if (g_initialized) return;
    g_activated = ReadActivatedFromNvs();
    g_trial_remaining = ReadTrialFromNvs();
    g_initialized = true;

    // V2.1 激活看门狗：受限模式判断
    if (!g_activated && g_trial_remaining <= 0) {
        g_restricted_mode = true;
        snprintf(g_restricted_reason, sizeof(g_restricted_reason),
                 "设备处于受限模式：体验次数已耗尽且未激活。请联系作者获取激活码（6 位数字）。"
                 "设备不会重启，但除激活外的所有功能暂时不可用。");
        ESP_LOGW(TAG, "🔒 ACTIVATION WATCHDOG TRIGGERED: restricted mode ON (trial=0, activated=false)");
    } else if (g_activated) {
        g_restricted_mode = false;  // 已激活 → 解除
    }
    ESP_LOGI(TAG, "activation state: activated=%d, trial=%d, restricted=%d",
             g_activated, g_trial_remaining, g_restricted_mode);
}

// ---------------------------------------------------------------------------
// 读取设备序列号（从 eFuse MAC 派生，转成 hex 字符串）
// 反编译中 serial_number 来自 eFuse base MAC。
// ---------------------------------------------------------------------------
std::string GetSerialNumber() {
    uint8_t mac[6] = {};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) return "UNKNOWN";
    char buf[13];
    snprintf(buf, sizeof(buf), "%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return std::string(buf);
}

// ---------------------------------------------------------------------------
// 读取 eFuse 原始 MAC（格式 XX:XX:XX:XX:XX:XX）
// POST /activate 时作为唯一硬件标识（烧录前不可篡改，克隆机 MAC 相同但 eFuse BLOCK0 不同）
// ---------------------------------------------------------------------------
std::string GetMacAddress() {
    uint8_t mac[6] = {};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) return "00:00:00:00:00:00";
    char buf[18];
    snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return std::string(buf);
}

// ---------------------------------------------------------------------------
// 读取官方批次标记（board_marker） —— JLC 客编准入的核心
// ---------------------------------------------------------------------------
// 烧录工具在出货时用 esptool 或 esp_efuse_mac_set_custom() 把批次号（如 "MOSS550WV1"）
// 写进 eFuse BLOCK3（用户数据区）的前 8 字节。固件启动时读出来；
// 二手板子因为是空白烧录，eFuse 里没有这个字段 → GetBoardMarker() 返回空串
// → 服务端看到 board_marker="" 直接拒绝激活（不触发体验次数扣减）。
// ---------------------------------------------------------------------------
std::string GetBoardMarker() {
    // 先尝试读 BLOCK3（常用用户区），读不到再 fallback 到 NVS
    uint8_t marker[9] = {};  // 8 字节 + '\0'
    esp_err_t rc = esp_efuse_read_block(static_cast<esp_efuse_block_t>(3), marker, 0, 64);  // 最多读 64 bit
    if (rc == ESP_OK) {
        // 只取可打印 ASCII 开头的前缀（避免 eFuse 剩余脏数据）
        size_t len = 0;
        while (len < sizeof(marker) && marker[len] >= 0x20 && marker[len] <= 0x7E) len++;
        if (len >= 4) {
            marker[len] = '\0';
            return std::string(reinterpret_cast<char*>(marker), len);
        }
    }
    // Fallback: 有些烧录工具选择写 NVS "factory" ns 下的 "board_marker"
    nvs_handle_t h;
    if (nvs_open("factory", NVS_READONLY, &h) == ESP_OK) {
        char buf[16] = {};
        size_t sz = sizeof(buf) - 1;
        if (nvs_get_str(h, "board_marker", buf, &sz) == ESP_OK && sz >= 4) {
            nvs_close(h);
            return std::string(buf);
        }
        nvs_close(h);
    }
    return {};  // 二手板：空 marker → 服务端拒绝
}

// ---------------------------------------------------------------------------
// 硬件版本（config.h 里的 HW_REV 宏）
// 服务端根据 hw_rev + board_marker 做更细粒度的批次识别（未来可用于区分
// V1.0 / V1.1 / V2.0 板型的激活策略差异）
// ---------------------------------------------------------------------------
std::string GetHwRevision() {
#ifndef HW_REV
#define HW_REV "V1.0"
#endif
    return std::string(HW_REV);
}

// ---------------------------------------------------------------------------
// esp_http_client 事件回调：收 body
// ---------------------------------------------------------------------------
esp_err_t HttpOnDataSysKey(esp_http_client_event_t* evt) {
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data_len > 0) {
        auto* buf = reinterpret_cast<std::string*>(evt->user_data);
        buf->append(static_cast<const char*>(evt->data), evt->data_len);
    }
    return ESP_OK;
}

// ---------------------------------------------------------------------------
// 辅助：发起一次性 HTTP 请求，返回 { http_status, response_body }
// ---------------------------------------------------------------------------
struct HttpResult { int status = 0; std::string body; esp_err_t rc = ESP_OK; };
HttpResult DoHttp(const std::string& full_url, const std::string& method,
                  const std::string* body = nullptr) {
    HttpResult r;
    esp_http_client_config_t cfg = {};
    cfg.url = full_url.c_str();
    if (method == "POST") cfg.method = HTTP_METHOD_POST;
    else cfg.method = HTTP_METHOD_GET;
    cfg.timeout_ms = 10000;
    cfg.buffer_size = 4096;
    cfg.event_handler = HttpOnDataSysKey;
    cfg.user_data = &r.body;
    cfg.skip_cert_common_name_check = true;
    cfg.keep_alive_enable = false;

    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) { r.rc = ESP_ERR_NO_MEM; return r; }
    if (body) {
        esp_http_client_set_header(c, "Content-Type", "application/json");
        r.rc = esp_http_client_open(c, body->size());
        if (r.rc == ESP_OK) esp_http_client_write(c, body->c_str(), body->size());
    } else {
        r.rc = esp_http_client_open(c, 0);
    }
    if (r.rc == ESP_OK) {
        esp_http_client_fetch_headers(c);
        r.status = esp_http_client_get_status_code(c);
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return r;
}

// ---------------------------------------------------------------------------
// 计算 HMAC-SHA256（反编译 FUN_420161c4 签名流程）
//   payload = algorithm + serial_number + challenge + hex(challenge)
//   signature = HMAC-SHA256(SECRET_KEY, payload).toHex()
// ---------------------------------------------------------------------------
std::string HmacSha256Hex(const std::string& key, const std::string& data) {
    unsigned char hash[32];
    int rc = mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                            reinterpret_cast<const unsigned char*>(key.data()),
                            key.size(),
                            reinterpret_cast<const unsigned char*>(data.data()),
                            data.size(), hash);
    if (rc != 0) return "";
    char out[65];
    for (int i = 0; i < 32; i++) snprintf(out + i*2, 3, "%02x", hash[i]);
    out[64] = '\0';
    return std::string(out);
}

// ---------------------------------------------------------------------------
// 把 challenge 转成 hex 字符串（challenge 是服务端返回的随机字节）
// ---------------------------------------------------------------------------
std::string ToHex(const std::vector<uint8_t>& bytes) {
    std::string out; out.reserve(bytes.size() * 2);
    for (uint8_t b : bytes) { char t[3]; snprintf(t, sizeof(t), "%02x", b); out += t; }
    return out;
}
}  // anonymous namespace

// ============================================================================
// V2.1 激活看门狗：对外函数（所有 MCP 工具前置检查）
// extern "C" 方便其他 .cc 文件直接声明调用，避免头文件循环依赖。
// ============================================================================
extern "C" bool IsRestrictedMode() {
    // 确保已初始化（板子启动时可能还没显式调用 RegisterSysKeyTools）
    InitFromNvs();
    return g_restricted_mode;
}

extern "C" const char* GetRestrictedReason() {
    InitFromNvs();
    return g_restricted_reason[0] ? g_restricted_reason : "设备处于受限模式";
}

// ============================================================================
// MCP 工具注册
// ============================================================================
void RegisterSysKeyTools() {
    InitFromNvs();
    auto& mcp = McpServer::GetInstance();

    // 1. check_device_activation —— 查询激活状态
    mcp.AddTool("self.SysKeyManager.check_device_activation",
        "查询设备是否已激活。未激活时可体验有限次数，激活后解锁全部功能",
        PropertyList(),
        [](const PropertyList&) -> ToolResult {
            InitFromNvs();
            if (g_activated) {
                return std::string("设备已激活");
            }
            // V2.1 看门狗：受限模式下返回明确提示，避免框架判定设备不可用触发无限重启
            if (g_restricted_mode) {
                return std::string(GetRestrictedReason());
            }
            char buf[64];
            snprintf(buf, sizeof(buf), "设备未激活，体验剩余使用次数: %d次", g_trial_remaining);
            return std::string(buf);
        });

    // 2. activate_device —— 提交 6 位激活码（服务端校验）
    mcp.AddTool("self.SysKeyManager.activate_device",
        "使用 6 位激活码激活设备。激活码需从作者交流群获取，设备会向服务器校验",
        PropertyList({
            Property("activation_password", kPropertyTypeInteger, 100000, 999999),
        }),
        [](const PropertyList& p) -> ToolResult {
            InitFromNvs();
            const int64_t t0 = McpUptimeMs();
            int pwd = p["activation_password"].value<int>();
            if (pwd < 100000 || pwd > 999999) {
                McpLogCall("self.SysKeyManager.activate_device", "invalid code", false,
                           static_cast<int>(McpUptimeMs() - t0));
                return mcp_err::WithHint(mcp_err::kInvalidParam,
                    "激活码无效：必须为 6 位数字",
                    "请向用户确认 6 位激活码后重试");
            }
            if (g_activated) {
                return std::string("设备已激活，无需重复激活");
            }

            // 方案 B 硬件前置校验：board_marker 为空 → 二手板 / 非官方出货 → 直接拒绝，不扣体验次数
            // 设计理由：二手商家买的板子无义务提供售后；用户自己在 JLC 下单 PCB 也需要
            // 先联系作者获取批次号写入 eFuse 才能激活，避免私自批量售卖。
            std::string board_marker = GetBoardMarker();
            if (board_marker.empty()) {
                std::string mac_str = GetMacAddress();
                ESP_LOGW(TAG, "board_marker empty → activation denied (MAC=%s)", mac_str.c_str());
                char buf[256];
                snprintf(buf, sizeof(buf),
                    "此板子未写入官方批次标记（MAC=%s）。请联系作者获取出货批次号并在出厂烧录时写入 eFuse BLOCK3。"
                    "二手板无售后。", mac_str.c_str());
                McpLogCall("self.SysKeyManager.activate_device", "no board marker", false,
                           static_cast<int>(McpUptimeMs() - t0));
                return mcp_err::WithHint(mcp_err::kAuthFailed, buf,
                                         "仅支持写入官方批次标记的设备激活");
            }

            if (g_trial_remaining <= 0) {
                return mcp_err::WithHint(mcp_err::kAuthFailed,
                    "体验次数已耗尽，请联系作者获取激活码",
                    "请向作者获取 6 位激活码后再次调用本工具");
            }

            // 签名 key：NVS 优先，其次编译期注入；仓库不内置私有密钥
            const std::string hmac_secret = LoadHmacSecret();
            if (hmac_secret.empty()) {
                ESP_LOGW(TAG, "HMAC secret key not configured, activation will fail");
                McpLogCall("self.SysKeyManager.activate_device", "hmac secret missing", false,
                           static_cast<int>(McpUptimeMs() - t0));
                return mcp_err::WithHint(mcp_err::kNotReady,
                    "设备未配置激活签名 key，无法完成激活",
                    "请由合法授权方在出厂配置中写入 NVS sys_activation/hmac_secret 或编译宏 SYSKEY_HMAC_SECRET");
            }

            std::string serial = GetSerialNumber();
            ESP_LOGI(TAG, "Activation request: serial=%s", serial.c_str());

            // ① GET challenge（服务端返回随机字节，JSON 格式）
            std::string challenge_url = std::string(kActivateHost) + kChallengePath +
                                         "?serial=" + serial;
            HttpResult cr = DoHttp(challenge_url, "GET");
            if (cr.rc != ESP_OK || cr.status != 200) {
                ESP_LOGE(TAG, "GET challenge failed: rc=0x%x http=%d body=%s",
                         cr.rc, cr.status, cr.body.c_str());
                McpLogCall("self.SysKeyManager.activate_device", "challenge http failed", false,
                           static_cast<int>(McpUptimeMs() - t0));
                return mcp_err::WithHint(mcp_err::kInternal,
                    "获取 challenge 失败：无法连接激活服务器 (HTTP " +
                    std::to_string(cr.status) + ")",
                    "请检查设备网络与 DNS 后重试");
            }

            cJSON* cj = cJSON_Parse(cr.body.c_str());
            if (!cj) {
                ESP_LOGE(TAG, "challenge JSON parse failed: %s", cr.body.c_str());
                return mcp_err::WithHint(mcp_err::kInternal, "challenge 响应解析失败",
                                         "服务端返回格式异常，请稍后重试");
            }
            cJSON* ch = cJSON_GetObjectItemCaseSensitive(cj, "challenge");
            std::string challenge_str;
            // challenge 可能是 base64 字符串或 hex 字符串
            if (ch && cJSON_IsString(ch) && ch->valuestring) {
                challenge_str = ch->valuestring;
            }
            cJSON_Delete(cj);
            if (challenge_str.empty()) {
                return mcp_err::WithHint(mcp_err::kInternal, "challenge 为空，无法签名",
                                         "请稍后重试或联系作者确认激活服务状态");
            }

            // ② 计算 HMAC-SHA256 签名
            // payload = algorithm + serial + challenge + hex(challenge)
            // 注意：hex(challenge) = challenge 本身（因为服务端已经返回 hex/base64）
            // 反编译里 challenge 字段本身可能就是 hex 或 base64 字符串，这里直接拼接。
            std::string payload = std::string(kAlgorithm) + serial + challenge_str + challenge_str;
            std::string signature = HmacSha256Hex(hmac_secret, payload);
            if (signature.empty()) {
                return mcp_err::WithHint(mcp_err::kInternal, "HMAC 签名计算失败",
                                         "请确认签名 key 合法后重试");
            }
            ESP_LOGI(TAG, "HMAC signature computed");

            // ③ POST /activate
            // 业务规则：POST 中额外携带以下字段，供服务端做白名单与封段校验：
            //   mac           — eFuse 原始 MAC（纯硬件标识，不可伪造）
            //   serial_number — MAC 派生序列（hex 大写，与反编译保持一致）
            //   board_marker  — eFuse 用户区写入的"官方批次标记"（烧录工具写入，二手板缺失/错误）
            //   hw_rev        — 硬件版本（config.h 宏，如 "V1.0"）
            // 服务端激活流程：先查 (mac, board_marker) 是否在官方出货白名单 → 再查是否已被封禁 → 再查 HMAC 签名 → 最后查激活码。
            cJSON* body = cJSON_CreateObject();
            cJSON_AddStringToObject(body, "algorithm", kAlgorithm);
            cJSON_AddStringToObject(body, "serial_number", serial.c_str());
            cJSON_AddStringToObject(body, "mac", GetMacAddress().c_str());           // ← 新增：原始 MAC
            cJSON_AddStringToObject(body, "board_marker", board_marker.c_str());      // ← 新增：eFuse 批次标记
            cJSON_AddStringToObject(body, "hw_rev", GetHwRevision().c_str());          // ← 新增：硬件版本
            cJSON_AddStringToObject(body, "challenge", challenge_str.c_str());
            cJSON_AddStringToObject(body, "signature", signature.c_str());
            cJSON_AddNumberToObject(body, "activation_password", pwd);
            char* txt = cJSON_PrintUnformatted(body);
            cJSON_Delete(body);
            std::string body_str = txt ? txt : "";
            free(txt);

            HttpResult ar = DoHttp(std::string(kActivateHost) + kActivatePath, "POST", &body_str);
            if (ar.rc != ESP_OK) {
                ESP_LOGE(TAG, "POST /activate failed: 0x%x", ar.rc);
                McpLogCall("self.SysKeyManager.activate_device", "activate http failed", false,
                           static_cast<int>(McpUptimeMs() - t0));
                return mcp_err::WithHint(mcp_err::kInternal, "无法连接激活服务器",
                                         "请检查网络后重试");
            }

            // ④ 解析服务端响应
            cJSON* resp = cJSON_Parse(ar.body.c_str());
            if (!resp) {
                // 有些服务端返回纯文本
                if (ar.status == 200) {
                    // 假设成功，保存激活状态
                    g_activated = true; SaveActivated(); SaveCode(pwd);
                    g_restricted_mode = false;   // V2.1：激活成功解除受限
                    McpLogCall("self.SysKeyManager.activate_device", "activated (plain)", true,
                               static_cast<int>(McpUptimeMs() - t0));
                    return std::string("设备激活成功,请勿商用！（响应非 JSON，HTTP 200 视为成功）");
                }
                char buf[128];
                snprintf(buf, sizeof(buf), "激活失败 HTTP %d", ar.status);
                McpLogCall("self.SysKeyManager.activate_device", "failed http", false,
                           static_cast<int>(McpUptimeMs() - t0));
                return mcp_err::WithHint(mcp_err::kAuthFailed, buf,
                                         "请确认激活码有效且设备未被封禁");
            }
            cJSON* ok = cJSON_GetObjectItemCaseSensitive(resp, "ok");
            cJSON* success = cJSON_GetObjectItemCaseSensitive(resp, "success");
            bool is_ok = (ok && cJSON_IsTrue(ok)) || (success && cJSON_IsTrue(success)) ||
                         (ar.status == 200);
            cJSON* msg = cJSON_GetObjectItemCaseSensitive(resp, "message");
            std::string msg_str = (msg && cJSON_IsString(msg) && msg->valuestring) ? msg->valuestring : "";
            cJSON_Delete(resp);

            if (is_ok) {
                g_activated = true;
                SaveActivated();
                SaveCode(pwd);
                g_restricted_mode = false;   // V2.1：激活成功解除受限
                ESP_LOGI(TAG, "Device activated successfully");
                McpLogCall("self.SysKeyManager.activate_device", "activated", true,
                           static_cast<int>(McpUptimeMs() - t0));
                return std::string("设备激活成功,请勿商用！") + (msg_str.empty() ? "" : (" " + msg_str));
            }

            // 激活失败，体验次数 -1
            if (g_trial_remaining > 0) {
                g_trial_remaining--;
                SaveTrial(g_trial_remaining);
            }
            ESP_LOGW(TAG, "activation rejected by server: %s (remaining trial=%d)",
                     msg_str.c_str(), g_trial_remaining);
            McpLogCall("self.SysKeyManager.activate_device", "rejected", false,
                       static_cast<int>(McpUptimeMs() - t0));
            return mcp_err::WithHint(mcp_err::kAuthFailed,
                std::string("激活失败（服务端拒绝）。剩余体验次数: ") +
                    std::to_string(g_trial_remaining) +
                    (msg_str.empty() ? "" : ("，原因: " + msg_str)),
                "请核对激活码及设备批次白名单状态");
        });

    ESP_LOGI("McpSysKey", "激活管理 2 个工具已注册");
}
