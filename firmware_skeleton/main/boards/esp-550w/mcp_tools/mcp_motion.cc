// ============================================================================
// 文件：mcp_tools/mcp_motion.cc
// 模块：其他 MCP 工具（3 个）
// 职责：注册 self.system.announce_time（本地时间播报）、
//       self.system.verifyUserPwd（敏感操作口令校验）、
//       self.system.set_wake_word（唤醒词保存与运行时应用）。
// 依据：反编译 FUN_42021094 与字符串 self.system.announce_time / verifyUserPwd。
// 依赖：mcp_server.h、mcp_error.h、../mcp_logic.h、mcp_log.h、../wake_word_config.h、nvs.h、mbedtls/md.h。
// 注意：verifyUserPwd 使用 NVS SHA256 hash 校验与恒定时间比较，不存明文；
//       默认口令 hash 在首次启动写入 NVS，建议用户通过 Web 后台修改。
// ============================================================================
#include "mcp_motion.h"
#include "mcp_server.h"
#include "mcp_error.h"
#include "../mcp_logic.h"
#include "../mcp_log.h"
#include "../wake_word_config.h"
#include <esp_log.h>
#include <nvs.h>
#include <mbedtls/md.h>
#include <time.h>
#include <cstring>
#include <array>

#define TAG "McpMotion"

// V2.1 激活看门狗：受限模式下拒绝所有非激活 MCP 工具调用
extern "C" bool IsRestrictedMode();
extern "C" const char* GetRestrictedReason();
#define CHECK_RESTRICTED() if (IsRestrictedMode()) return std::string(GetRestrictedReason());

// ---------------------------------------------------------------------------
// 激活码/敏感操作口令的 SHA256 校验实现
// - NVS 命名空间：sys_pwd，键：sha256（32 字节 blob）
// - 默认口令：若 NVS 里没存，首次用下面 DEFAULT_PWD 初始化
//   （用户应在 Web 后台 /api/password 修改自己的口令）
// - 存 hash 不存明文：即使 NVS 导出也无法还原原始口令
// ---------------------------------------------------------------------------
namespace {
constexpr const char* kPwdNs = "sys_pwd";
constexpr const char* kPwdKey = "sha256";
constexpr const char* kDefaultPwd = "moss-550w";  // 敏感操作默认口令，建议修改

// 计算字符串的 SHA256（32 字节原始 hash）
std::array<uint8_t, 32> Sha256(const std::string& s) {
    std::array<uint8_t, 32> out{};
    mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
               reinterpret_cast<const unsigned char*>(s.data()),
               s.size(), out.data());
    return out;
}

// 恒定时间比较，避免通过耗时差异推断 hash 前缀
bool ConstantTimeEqual(const std::array<uint8_t, 32>& a,
                       const std::array<uint8_t, 32>& b) {
    uint8_t diff = 0;
    for (size_t i = 0; i < a.size(); ++i) diff |= static_cast<uint8_t>(a[i] ^ b[i]);
    return diff == 0;
}

// 读 NVS 里存的 hash；若不存在返回 false
bool LoadHash(std::array<uint8_t, 32>& out) {
    nvs_handle_t h;
    if (nvs_open(kPwdNs, NVS_READONLY, &h) != ESP_OK) return false;
    size_t sz = 32;
    esp_err_t rc = nvs_get_blob(h, kPwdKey, out.data(), &sz);
    nvs_close(h);
    return rc == ESP_OK && sz == 32;
}

// 写 hash 到 NVS
bool SaveHash(const std::array<uint8_t, 32>& hash) {
    nvs_handle_t h;
    if (nvs_open(kPwdNs, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t rc = nvs_set_blob(h, kPwdKey, hash.data(), 32);
    if (rc == ESP_OK) nvs_commit(h);
    nvs_close(h);
    return rc == ESP_OK;
}

// 保证 NVS 里有默认 hash（首次启动时初始化一次）
bool EnsureDefaultHash() {
    std::array<uint8_t, 32> dummy{};
    if (LoadHash(dummy)) return true;            // 已有
    auto h = Sha256(kDefaultPwd);
    bool ok = SaveHash(h);
    if (ok) ESP_LOGI(TAG, "Default password hash initialized in NVS");
    return ok;
}

int ElapsedMs(int64_t start_ms) {
    int64_t d = McpUptimeMs() - start_ms;
    if (d < 0) d = 0;
    if (d > 0x7FFFFFFF) d = 0x7FFFFFFF;
    return static_cast<int>(d);
}
}  // anonymous namespace

void RegisterMotionTools() {
    auto& mcp = McpServer::GetInstance();

    // 1. 播报时间
    mcp.AddTool("self.system.announce_time",
        "播报当前本地时间，返回中文时间字符串供语音合成朗读；设备未完成网络对时会给出明确提示",
        PropertyList(),
        [](const PropertyList&) -> ToolResult {
            CHECK_RESTRICTED()
            time_t now = time(nullptr);
            // 2020-01-01 之前视为尚未 NTP 对时，避免播报 1970 年误导用户
            if (now < 1577836800) {
                return mcp_err::WithHint(mcp_err::kNotReady,
                    "设备尚未完成网络对时，暂无法播报准确时间",
                    "请确认 Wi-Fi 可访问互联网并等待 NTP 同步后再试");
            }
            struct tm timeinfo;
            localtime_r(&now, &timeinfo);
            char buf[32];
            strftime(buf, sizeof(buf), "现在时间是 %H点%M分", &timeinfo);
            return std::string(buf);
        });

    // 2. verifyUserPwd —— 用户口令校验（SHA256 + NVS）
    mcp.AddTool("self.system.verifyUserPwd",
        "校验用户口令，用于确认敏感操作（OTA 升级、电机复位、设备重启等）；默认口令为 moss-550w",
        PropertyList({ Property("password", kPropertyTypeString, std::string("")) }),
        [](const PropertyList& p) -> ToolResult {
            CHECK_RESTRICTED()
            const int64_t t0 = McpUptimeMs();
            std::string input = p["password"].value<std::string>();
            if (input.empty()) {
                return mcp_err::WithHint(mcp_err::kInvalidParam, "口令不能为空",
                                         "请让用户重新输入设备口令");
            }

            if (!EnsureDefaultHash()) {
                ESP_LOGE(TAG, "NVS unavailable: cannot verify password");
                return mcp_err::WithHint(mcp_err::kInternal, "系统存储不可用，校验失败",
                                         "请检查 NVS 分区是否正常");
            }

            std::array<uint8_t, 32> stored{};
            if (!LoadHash(stored)) {
                return mcp_err::WithHint(mcp_err::kInternal, "口令校验存储损坏",
                                         "请重新烧录或恢复 NVS 中的 sys_pwd 配置");
            }

            auto input_hash = Sha256(input);
            bool match = ConstantTimeEqual(input_hash, stored);
            ESP_LOGI(TAG, "verifyUserPwd: %s", match ? "OK" : "FAIL");
            McpLogCall("self.system.verifyUserPwd", match ? "ok" : "fail", match,
                       ElapsedMs(t0));
            return match
                ? std::string("口令正确，操作已授权")
                : mcp_err::WithHint(mcp_err::kAuthFailed, "口令错误",
                                    "请重新向用户确认口令；默认口令为 moss-550w，可在 Web 后台修改");
        });

    // 3. set_wake_word —— 修改唤醒词（550W 扩展：NVS 持久化 + MultiNet 运行时应用）
    mcp.AddTool("self.system.set_wake_word",
        "修改设备唤醒词。pinyin 为拼音（如 mo si 表示 MOSS），display 为唤醒后显示文本，threshold 为灵敏度 1-99（越小越灵敏）。仅 MultiNet 自定义唤醒词引擎下即时生效。",
        PropertyList({
            Property("pinyin", kPropertyTypeString, std::string(WakeWordConfig::DefaultPinyin())),
            Property("display", kPropertyTypeString, std::string(WakeWordConfig::DefaultDisplay())),
            Property("threshold", kPropertyTypeInteger, WakeWordConfig::DefaultThreshold(), 1, 99),
        }),
        [](const PropertyList& p) -> ToolResult {
            CHECK_RESTRICTED()
            const int64_t t0 = McpUptimeMs();
            std::string pinyin = mcp_logic::Trim(p["pinyin"].value<std::string>());
            std::string display = mcp_logic::Trim(p["display"].value<std::string>());
            int threshold = p["threshold"].value<int>();
            if (pinyin.empty()) {
                return mcp_err::WithHint(mcp_err::kInvalidParam,
                    "唤醒词拼音不能为空",
                    "pinyin 示例：\"mo si\"（对应 MOSS）或 \"xiao ai tong xue\"");
            }
            if (!mcp_logic::IsValidWakeThreshold(threshold)) {
                return mcp_err::WithHint(mcp_err::kInvalidParam,
                    "唤醒灵敏度 threshold 无效：必须为 1-99",
                    "数值越小越灵敏，常用范围 10-60");
            }
            if (mcp_logic::HasControlChars(pinyin) || mcp_logic::HasControlChars(display)) {
                return mcp_err::WithHint(mcp_err::kInvalidParam,
                    "唤醒词包含非法控制字符",
                    "请使用普通拼音与显示文本");
            }
            bool applied = false;
            if (!WakeWordConfig::GetInstance().SaveAndApply(pinyin, display, threshold, applied)) {
                McpLogCall("self.system.set_wake_word", "save failed", false, ElapsedMs(t0));
                return mcp_err::WithHint(mcp_err::kInvalidParam,
                    "唤醒词保存失败",
                    "请确认拼音非空且 NVS 可用");
            }
            McpLogCall("self.system.set_wake_word", pinyin, true, ElapsedMs(t0));
            return applied
                ? std::string("唤醒词已修改为 " + (display.empty() ? pinyin : display) + "，已立即生效")
                : std::string("唤醒词已保存，但当前为固定唤醒词引擎，需切换 MultiNet 后生效");
        });

    ESP_LOGI("McpMotion", "其他 3 个工具已注册");
}
