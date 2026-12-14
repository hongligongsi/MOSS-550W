// ============================================================================
// 文件：mcp_tools/mcp_syskey.h
// 模块：激活管理工具注册声明
// 职责：声明 RegisterSysKeyTools()，注册 2 个激活相关工具。
// 依据：反编译 FUN_4201cd48 / SysKeyManager；HMAC-SHA256 激活流程见报告第 6 章。
// 依赖：mcp_server.h。
// ============================================================================
#ifndef MCP_SYSKEY_H
#define MCP_SYSKEY_H

// 激活管理 2 个工具注册（对应反编译 FUN_4201cd48 / SysKeyManager）
// 注意：只实现"提交激活码给服务端校验"的客户端骨架，不含任何绕过逻辑
void RegisterSysKeyTools();

#endif // MCP_SYSKEY_H
