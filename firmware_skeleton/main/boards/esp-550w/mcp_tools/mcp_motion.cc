// ============================================================================
// 文件：mcp_tools/mcp_motion.cc
// 模块：其他 MCP 工具（2 个）
// 职责：注册 self.system.announce_time（本地时间播报）与 self.system.verifyUserPwd（敏感操作口令校验）。
// 依据：反编译 FUN_42021094 与字符串 self.system.announce_time / verifyUserPwd。
// 依赖：mcp_server.h、<time.h>。
// 注意：verifyUserPwd 为骨架占位，未接入真实口令存储；上板前须补齐，否则敏感操作缺少校验。
// ============================================================================
#include "mcp_motion.h"
#include "mcp_server.h"
#include <esp_log.h>
#include <time.h>

// ============================================================================
// 其他 MCP 工具（2 个）—— 对应反编译 FUN_42021094 等
// 反编译证据：self.system.announce_time（播报时间）、verifyUserPwd
// ============================================================================

void RegisterMotionTools() {
    auto& mcp = McpServer::GetInstance();

    // 播报时间
    mcp.AddTool("self.system.announce_time",
        "播报当前时间，返回本地时间字符串供语音合成朗读",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            time_t now = time(nullptr);
            struct tm timeinfo;
            localtime_r(&now, &timeinfo);
            char buf[32];
            strftime(buf, sizeof(buf), "现在时间是 %H点%M分", &timeinfo);
            return std::string(buf);
        });

    // verifyUserPwd —— 用户口令校验（骨架占位）
    mcp.AddTool("self.system.verifyUserPwd",
        "校验用户口令，用于确认敏感操作",
        PropertyList({ Property("password", kPropertyTypeString, std::string("")) }),
        [](const PropertyList& p) -> ReturnValue {
            (void)p;
            // 骨架不实现具体口令逻辑，避免与作者私有机制冲突
            return std::string("骨架占位：口令校验需按实际项目配置");
        });

    ESP_LOGI("McpMotion", "其他 2 个工具已注册");
}
