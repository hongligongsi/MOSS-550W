// ============================================================================
// 文件：mcp_tools/mcp_stepper.h
// 模块：姿态控制 MCP 工具注册声明
// 职责：声明 RegisterStepperTools()，供板型构造函数调用以注册 7 个云台工具。
// 依据：反编译 FUN_4201f5a8 工具注册函数；报告第 7.3 节参数规则。
// 依赖：mcp_server.h、../stepper_motor.h。
// ============================================================================
#ifndef MCP_STEPPER_H
#define MCP_STEPPER_H

// 姿态控制 7 个工具注册（对应反编译 FUN_4201f5a8）
// 工具名与参数校验均来自反编译字符串证据（报告第 8.2 / 7.3 节）
void RegisterStepperTools();

#endif // MCP_STEPPER_H
