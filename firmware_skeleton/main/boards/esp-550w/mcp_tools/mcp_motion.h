// ============================================================================
// 文件：mcp_tools/mcp_motion.h
// 模块：其他 MCP 工具注册声明
// 职责：声明 RegisterMotionTools()，注册播报时间与口令校验 2 个工具。
// 依据：反编译 FUN_42021094 等；字符串 self.system.announce_time、verifyUserPwd。
// 依赖：mcp_server.h。
// ============================================================================
#ifndef MCP_MOTION_H
#define MCP_MOTION_H

// 其他工具：播报时间、verifyUserPwd（对应反编译 FUN_42021094 等）
void RegisterMotionTools();

#endif // MCP_MOTION_H
