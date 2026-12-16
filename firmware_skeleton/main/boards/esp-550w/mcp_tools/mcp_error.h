// ============================================================================
// 文件：mcp_tools/mcp_error.h
// 模块：MCP 工具统一错误码前缀
// 职责：定义稳定的错误码字符串，返回体格式为 "[E_XXX] 中文说明"，便于云端/日志/测试识别。
// 依据：Roadmap 第五阶段「增加错误码」。
// 依赖：仅 C++ 标准库。
// ============================================================================
#ifndef MCP_ERROR_H
#define MCP_ERROR_H

#include <string>

namespace mcp_err {

constexpr const char* kInvalidParam = "[E_INVALID_PARAM]";  // 参数越界或格式错误
constexpr const char* kMotorBusy    = "[E_MOTOR_BUSY]";     // 步进电机正忙
constexpr const char* kBusy         = "[E_BUSY]";           // 其他独占动作进行中
constexpr const char* kConflict     = "[E_CONFLICT]";       // 资源冲突（端口/摄像头/动作互斥）
constexpr const char* kAuthFailed   = "[E_AUTH_FAILED]";    // 口令或授权校验失败
constexpr const char* kNotRunning   = "[E_NOT_RUNNING]";    // 目标服务未运行
constexpr const char* kNotFound     = "[E_NOT_FOUND]";      // 预设/配置项不存在
constexpr const char* kInternal     = "[E_INTERNAL]";       // 内部失败

inline std::string Format(const char* code, const std::string& message) {
    return std::string(code) + " " + message;
}

}  // namespace mcp_err

#endif // MCP_ERROR_H
