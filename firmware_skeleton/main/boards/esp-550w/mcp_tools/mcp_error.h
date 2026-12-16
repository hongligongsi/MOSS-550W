// ============================================================================
// 文件：mcp_tools/mcp_error.h
// 模块：MCP 工具统一错误码前缀与操作引导
// 职责：定义稳定的错误码字符串，返回体格式为 "[E_XXX] 中文说明"，便于云端/日志/测试识别；
//       提供 Format / WithHint 生成带操作建议的错误信息，降低模型误调用后的排查成本。
// 依据：Roadmap 第五阶段「增加错误码」「完善错误提示」。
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
constexpr const char* kNotReady     = "[E_NOT_READY]";      // 服务/时间/配置尚未就绪
constexpr const char* kInternal     = "[E_INTERNAL]";       // 内部失败

inline std::string Format(const char* code, const std::string& message) {
    return std::string(code) + " " + message;
}

// 带操作建议的错误： "[E_XXX] 原因（建议：引导文案）"
inline std::string WithHint(const char* code, const std::string& message,
                            const std::string& hint) {
    std::string out = std::string(code) + " " + message;
    if (!hint.empty()) out += "（建议：" + hint + "）";
    return out;
}

// 错误码对应的默认引导（需要调用方没有更具体提示时使用）
inline const char* DefaultHint(const char* code) {
    if (code == kInvalidParam) return "请检查参数范围后重试，可先查询对应 get_status/status 工具";
    if (code == kMotorBusy)    return "请等待旋转完成，或先调用 self.motion.stop 停止后再试";
    if (code == kBusy)         return "请稍后重试，必要时先停止占用资源的独占动作";
    if (code == kConflict)     return "请检查天眼/本地 OTA/摄像头等资源占用情况后重试";
    if (code == kAuthFailed)   return "请确认口令正确；敏感操作需重新确认身份";
    if (code == kNotRunning)   return "请先调用对应的 start 工具启动服务";
    if (code == kNotFound)     return "请先用 list_presets 查看已有预设，或用状态查询工具确认目标是否存在";
    if (code == kNotReady)     return "请等待网络/配置就绪后重试";
    if (code == kInternal)     return "请查看设备日志或稍后重试";
    return "请核对调用参数后重试";
}

}  // namespace mcp_err

#endif // MCP_ERROR_H
