// ============================================================================
// 文件：mcp_log.h
// 模块：MCP 工具调用日志（环形缓冲）
// 职责：记录最近 N 次 MCP 工具调用（时间戳/工具名/摘要），供 Web 后台查看。
// 依据：Roadmap 第五阶段「增加工具调用日志」。
// 依赖：仅 C++ 标准库。
// ============================================================================
#ifndef ESP_550W_MCP_LOG_H
#define ESP_550W_MCP_LOG_H

#include <string>

// 记录一次工具调用（detail 为参数或结果摘要，过长会被截断）
void McpLogCall(const std::string& tool, const std::string& detail);

// 返回 JSON 数组：[{"t":12345,"tool":"...","detail":"..."}, ...]（最新在前）
std::string McpLogToJson();

#endif // ESP_550W_MCP_LOG_H
