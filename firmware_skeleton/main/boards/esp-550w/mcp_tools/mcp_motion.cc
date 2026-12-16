// ============================================================================
// 文件：mcp_tools/mcp_motion.cc
// 模块：其他 MCP 工具（2 个）
// 职责：注册 self.system.announce_time（本地时间播报）与
//       self.system.verifyUserPwd（敏感操作口令校验）。
// 依据：反编译 FUN_42021094 与字符串 self.system.announce_time / verifyUserPwd。
// 依赖：mcp_server.h、<time.h>、nvs.h、mbedtls/md.h。
// 注意：verifyUserPwd 真正实现了 NVS SHA256 hash 校验（非明文），
//       默认口令 hash 存 config.h 的 DEFAULT_SYS_PASSWORD_HASH；
//       首次启动 NVS 里没有时，会从默认值初始化。
// ============================================================================
#include "mcp_motion.h"
#include "mcp_server.h"
#include "mcp_error.h"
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
//   （用户应在 config.h 里改自己的口令）
// - 存 hash 不存明文：即使 NVS 导出也无法还原原始口令
// ---------------------------------------------------------------------------
namespace {
constexpr const char* kPwdNs = "sys_pwd";
constexpr const char* kPwdKey = "sha256";
constexpr const char* kDefaultPwd = "moss-550w";  // 敏感操作默认口令，建议改

// 计算字符串的 SHA256（32 字节原始 hash）
std::array<uint8_t, 32> Sha256(const std::string& s) {
    std::array<uint8_t, 32> out{};
    mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
               reinterpret_cast<const unsigned char*>(s.data()),
               s.size(), out.data());
    return out;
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
}  // anonymous namespace

void RegisterMotionTools() {
    auto& mcp = McpServer::GetInstance();

    // 播报时间
    mcp.AddTool("self.system.announce_time",
        "播报当前时间，返回本地时间字符串供语音合成朗读",
        PropertyList(),
        [](const PropertyList&) -> ToolResult {
            CHECK_RESTRICTED()
            time_t now = time(nullptr);
            struct tm timeinfo;
            localtime_r(&now, &timeinfo);
            char buf[32];
            strftime(buf, sizeof(buf), "现在时间是 %H点%M分", &timeinfo);
            return std::string(buf);
        });

    // verifyUserPwd —— 用户口令校验（SHA256 + NVS）
    mcp.AddTool("self.system.verifyUserPwd",
        "校验用户口令，用于确认敏感操作（OTA 升级、电机复位、设备重启等）",
        PropertyList({ Property("password", kPropertyTypeString, std::string("")) }),
        [](const PropertyList& p) -> ToolResult {
            CHECK_RESTRICTED()
            std::string input = p["password"].value<std::string>();
            if (input.empty()) {
                return mcp_err::Format(mcp_err::kInvalidParam, "口令不能为空");
            }

            if (!EnsureDefaultHash()) {
                ESP_LOGE(TAG, "NVS unavailable: cannot verify password");
                return mcp_err::Format(mcp_err::kInternal, "系统存储不可用，校验失败");
            }

            std::array<uint8_t, 32> stored{};
            if (!LoadHash(stored)) {
                return mcp_err::Format(mcp_err::kInternal, "口令校验存储损坏");
            }

            auto input_hash = Sha256(input);
            bool match = (input_hash == stored);
            ESP_LOGI(TAG, "verifyUserPwd: %s", match ? "OK" : "FAIL");
            McpLogCall("self.system.verifyUserPwd", match ? "ok" : "fail");
            return match ? std::string("口令正确，操作已授权")
                         : mcp_err::Format(mcp_err::kAuthFailed, "口令错误");
        });

    // set_wake_word —— 修改唤醒词（550W 扩展：NVS 持久化 + MultiNet 运行时应用）
    mcp.AddTool("self.system.set_wake_word",
        "修改设备唤醒词。pinyin 为拼音（如 mo si 表示 MOSS），display 为唤醒后显示文本，threshold 为灵敏度 1-99（越小越灵敏）。仅 MultiNet 自定义唤醒词引擎下即时生效。",
        PropertyList({
            Property("pinyin", kPropertyTypeString, std::string(WakeWordConfig::DefaultPinyin())),
            Property("display", kPropertyTypeString, std::string(WakeWordConfig::DefaultDisplay())),
            Property("threshold", kPropertyTypeInteger, WakeWordConfig::DefaultThreshold()),
        }),
        [](const PropertyList& p) -> ToolResult {
            CHECK_RESTRICTED()
            std::string pinyin = p["pinyin"].value<std::string>();
            std::string display = p["display"].value<std::string>();
            int threshold = p["threshold"].value<int>();
            bool applied = false;
            if (!WakeWordConfig::GetInstance().SaveAndApply(pinyin, display, threshold, applied)) {
                return mcp_err::Format(mcp_err::kInvalidParam, "唤醒词保存失败：拼音不能为空");
            }
            McpLogCall("self.system.set_wake_word", pinyin);
            return applied
                ? std::string("唤醒词已修改为 " + (display.empty() ? pinyin : display) + "，已立即生效")
                : std::string("唤醒词已保存，但当前为固定唤醒词引擎，需切换 MultiNet 后生效");
        });

    ESP_LOGI("McpMotion", "其他 3 个工具已注册");
}
