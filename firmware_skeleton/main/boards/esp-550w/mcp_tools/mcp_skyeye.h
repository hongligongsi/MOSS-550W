// ============================================================================
// 文件：mcp_tools/mcp_skyeye.h
// 模块：天眼工具与共享控制接口声明
// 职责：声明 4 个天眼 MCP 工具，以及供 Web 后台共享的摄像头绑定、启动、停止和状态查询接口。
// 依据：反编译 FUN_42020610（MossStreamServer 注册）、moss-cam 服务字符串与 setRedBreathLevel 红灯联动。
// 依赖：../camera_ov2640.h、../skyeye_stream.h。
// 注意：所有入口必须通过 SetSkyEyeRunning()，不要直接操作 HTTP 服务，否则 MCP、Web 和红灯状态会失步。
// ============================================================================
#ifndef MCP_SKYEYE_H
#define MCP_SKYEYE_H

#include "../camera_ov2640.h"
#include <string>

// 天眼视频 4 个工具 + 人形追踪 1 个工具注册。
void RegisterSkyEyeTools();

// 板级摄像头初始化完成后注入；未注入时启动天眼会失败。
void SetSkyEyeCamera(Ov2640Camera* camera);

// 共享控制接口：true=启动，false=停止；返回是否成功。
// 启动成功后天眼红灯=2，停止后天眼红灯=0。
bool IsSkyEyeRunning();
bool SetSkyEyeRunning(bool running);

// 最近一次启动/停止失败的具体原因（供 MCP 错误提示与 Web 后台使用）
const std::string& GetSkyEyeLastError();

#endif // MCP_SKYEYE_H
