// ============================================================================
// 文件：mcp_tools/mcp_local_ota.cc
// 模块：本地 OTA MCP 工具（2 个）
// 职责：注册 self.LocalOTA.start/stop；start 要求二次确认，开启时关闭天眼以避免HTTP 端口与摄像头资源冲突。
// 依据：反编译 FUN_4201b954 与日志 "需要再次询问是否'确认'开启本地OTA服务"；mDNS moss-ota.local；V2.0 更新日志的本地 OTA + 固件回滚能力。
// 依赖：mcp_server.h、esp_log.h。
// 注意：这是给复刻调试用的网页入口，真实 OTA 通道应走小智云端 api.tenclass.net/xiaozhi/ota/，板型 type 不可随意更改以免被官方固件覆盖。
// ============================================================================
#include "mcp_local_ota.h"
#include "mcp_server.h"
#include <esp_log.h>

// ============================================================================
// 本地 OTA MCP 工具（2 个）—— 对应反编译 FUN_4201b954
// ----------------------------------------------------------------------------
// 反编译证据：
//   - "self.LocalOTA.start" / "stop"
//   - 日志 "需要再次询问是否'确认'开启本地OTA服务"（二次确认防误触）
//   - mDNS moss-ota.local；固件内嵌完整 OTA 网页 page1_0x354d2.html
//   - 启动会关闭天眼服务避免端口/摄像头冲突
//   - 支持固件回滚（V2.0 更新日志）
// ============================================================================

static bool g_local_ota_running = false;

void RegisterLocalOtaTools() {
    auto& mcp = McpServer::GetInstance();

    // 1. LocalOTA.start —— 需二次确认才真正开启
    mcp.AddTool("self.LocalOTA.start",
        "开启本地OTA升级服务。开启后可在浏览器打开 http://moss-ota.local 上传固件，"
        "需要用户明确确认后才能开启，开启会暂时关闭天眼服务",
        PropertyList({
            Property("confirm", kPropertyTypeString, std::string("")),
        }),
        [](const PropertyList& p) -> ReturnValue {
            std::string confirm = p["confirm"].value<std::string>();
            // 二次确认：必须再次明确"确认"，防止 AI 误触导致服务异常
            if (confirm != "确认") {
                return std::string("需要再次询问是否'确认'开启本地OTA服务");
            }
            if (g_local_ota_running) {
                return std::string("本地OTA服务已在运行");
            }
            // 骨架占位：真实实现先关天眼 -> 启动 HTTP server 托管 page1 HTML
            g_local_ota_running = true;
            ESP_LOGI("LocalOTA", "LocalOTA server at http://moss-ota.local");
            return std::string("本地OTA服务已启动，请在浏览器打开 http://moss-ota.local");
        });

    // 2. LocalOTA.stop —— 关闭 OTA 服务
    mcp.AddTool("self.LocalOTA.stop",
        "关闭本地OTA升级服务",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            if (!g_local_ota_running) {
                return std::string("本地OTA服务未在运行");
            }
            g_local_ota_running = false;
            ESP_LOGI("LocalOTA", "LocalOTA server stopped");
            return std::string("本地OTA服务已关闭");
        });

    ESP_LOGI("McpLocalOta", "本地OTA 2 个工具已注册");
}
