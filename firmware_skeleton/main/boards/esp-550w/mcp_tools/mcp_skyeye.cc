// ============================================================================
// 文件：mcp_tools/mcp_skyeye.cc
// 模块：天眼视频 MCP 工具（4 个）
// 职责：注册 self.SkyEye.start/stop/get_status/get_ip，维护全局推流状态，并在启停时联动天眼红色指示灯（隐私提示）。
// 依据：反编译 FUN_42020610：推流成功路径调 FUN_4201b418(...,2) 红灯常亮，失败/停止路径调 (...,0) 渐灭；未激活时日志 "设备未激活，将跳过姿态和天眼服务"。
// 依赖：mcp_server.h、../ws2812_led.h。
// 注意：MossStreamServer 的 MJPEG 推流本体仍是骨架占位，但状态与灯效联动已按原厂语义完整还原。
// ============================================================================
#include "mcp_skyeye.h"
#include "mcp_server.h"
#include "../ws2812_led.h"        // 天眼启停联动红色指示灯
#include <esp_log.h>

// ============================================================================
// 天眼视频 MCP 工具（4 个）—— 对应反编译 FUN_42020610
// ----------------------------------------------------------------------------
// 反编译证据：
//   - register_tool(..., "self.SkyEye.start", ...)
//   - "self.SkyEye.stop" / "get_status" / "get_ip"
//   - 日志 "MossStreamServer" —— 启动 MJPEG 推流服务器
//   - mDNS 主机名 moss-cam.local（固件字符串）
//   - 未激活时跳过："设备未激活，将跳过姿态和天眼服务"
//
// ★ 灯效联动（本次补全）：
//   反编译 FUN_42020610 在推流成功路径调用 FUN_4201b418(..., 2)（红灯常亮），
//   在摄像头初始化失败 / 激活失败路径调用 FUN_4201b418(..., 0)（红灯渐灭）。
//   这实现了"摄像头工作时红灯亮"的隐私提示，下面逐点还原。
// ============================================================================

// 推流服务状态（骨架用静态变量模拟，真实实现是 MossStreamServer 实例）
// 提升为公共接口：MCP 工具与 Web 后台（admin_server.cc）共享同一状态
static bool g_skyeye_running = false;

bool IsSkyEyeRunning() {
    return g_skyeye_running;
}

// 唯一允许修改推流状态的入口（MCP 工具与 Web 后台共用）。
// 状态未变化时直接返回，避免重复触发灯效；
// 变化时联动 setRedBreathLevel(2/0)，复刻 FUN_42020610 的隐私提示语义。
void SetSkyEyeRunning(bool running) {
    if (g_skyeye_running == running) return;
    g_skyeye_running = running;
    // 对应 FUN_42020610：启动成功 setRedBreathLevel(2)，失败/停止 (0)
    MossLedStrip::GetInstance().SetRedBreathLevel(running ? 2 : 0);
}

void RegisterSkyEyeTools() {
    auto& mcp = McpServer::GetInstance();

    // 1. SkyEye.start —— 启动 MJPEG 推流
    mcp.AddTool("self.SkyEye.start",
        "开启天眼服务，启动后可通过 http://moss-cam.local 在局域网网页查看实时画面",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            if (g_skyeye_running) {
                return std::string("天眼服务已在运行");
            }
            // 骨架占位：真实实现启动 MossStreamServer（HTTP + MJPEG over camera）
            SetSkyEyeRunning(true);   // 含红灯联动

            ESP_LOGI("SkyEye", "MossStreamServer started at http://moss-cam.local");
            return std::string("天眼服务已启动，请在浏览器打开 http://moss-cam.local");
        });

    // 2. SkyEye.stop —— 关闭推流（释放摄像头给本地 OTA / 拍照）
    mcp.AddTool("self.SkyEye.stop",
        "关闭天眼服务，释放摄像头资源",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            if (!g_skyeye_running) {
                return std::string("天眼服务未在运行");
            }
            SetSkyEyeRunning(false);  // 含红灯渐灭

            ESP_LOGI("SkyEye", "MossStreamServer stopped");
            return std::string("天眼服务已关闭");
        });

    // 3. SkyEye.get_status —— 查询运行状态
    mcp.AddTool("self.SkyEye.get_status",
        "查询天眼服务当前是否在运行",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            return g_skyeye_running ? std::string("运行中") : std::string("已停止");
        });

    // 4. SkyEye.get_ip —— 获取推流地址
    mcp.AddTool("self.SkyEye.get_ip",
        "获取天眼视频流的局域网访问地址",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            // 骨架返回 mDNS 名，真实实现可拼接具体 IP:端口
            return std::string("http://moss-cam.local");
        });

    ESP_LOGI("McpSkyEye", "天眼 4 个工具已注册");
}
