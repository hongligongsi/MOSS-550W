// ============================================================================
// 文件：mcp_tools/mcp_skyeye.h
// 模块：天眼工具与共享状态声明
// 职责：声明 4 个天眼工具的注册函数，以及供 Web 后台共享的 IsSkyEyeRunning()/SetSkyEyeRunning() 公共接口。
// 依据：反编译 FUN_42020610（MossStreamServer 注册）与 moss-cam.local 字符串。
// 依赖：mcp_server.h、../ws2812_led.h。
// 注意：SetSkyEyeRunning 内部联动 setRedBreathLevel(2/0)，不要直接改静态变量，否则灯效与状态会失步。
// ============================================================================
#ifndef MCP_SKYEYE_H
#define MCP_SKYEYE_H

// 天眼视频 4 个工具注册（对应反编译 FUN_42020610）
// MJPEG 推流 http://moss-cam.local，启动会占用摄像头
void RegisterSkyEyeTools();

// 天眼运行状态（MCP 工具与 Web 后台共享，切换时联动红灯 FUN_4201b418）
bool IsSkyEyeRunning();
void SetSkyEyeRunning(bool running);   // 内部联动 SetRedBreathLevel(2/0)

#endif // MCP_SKYEYE_H
