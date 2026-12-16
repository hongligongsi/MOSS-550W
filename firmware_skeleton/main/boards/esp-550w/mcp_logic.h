// ============================================================================
// 文件：mcp_logic.h
// 模块：MCP 工具公共纯逻辑（不依赖 ESP-IDF，可在主机单测）
// 职责：参数边界校验、文本归一化、确认词判断、高频调用冷却器，
//       统一 MCP 工具的参数语义，减少各回调中的重复代码与边界遗漏。
// 依赖：仅 C++14 标准库。
// ============================================================================
#ifndef ESP_550W_MCP_LOGIC_H
#define ESP_550W_MCP_LOGIC_H

#include <cstdint>
#include <cctype>
#include <string>

namespace mcp_logic {

constexpr int kMinAngle = 1;
constexpr int kMaxAngle = 360;
constexpr int kMinRpm = 0;       // 与云端/原厂提示保持一致（内部把 0 钳位到 1）
constexpr int kMaxRpm = 15;
constexpr size_t kMinPresetNameLen = 1;
constexpr size_t kMaxPresetNameLen = 15;
constexpr int kMinWakeThreshold = 1;
constexpr int kMaxWakeThreshold = 99;
constexpr int kTrackOff = 0;
constexpr int kTrackOn = 1;
constexpr int kMinKpX10 = 1;
constexpr int kMaxKpX10 = 200;
// 闭环 PID 增益采用 ×100 定点：Kp 0.10-5.00（1/s），Ki/Kd 0.00-5.00
constexpr int kMinKpX100 = 10;
constexpr int kMaxKpX100 = 500;
constexpr int kMinGainX100 = 0;
constexpr int kMaxGainX100 = 500;

// 去除首尾 ASCII 空白（空格 / Tab / CR / LF）
inline std::string Trim(const std::string& s) {
    size_t begin = 0;
    size_t end = s.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(s[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    if (begin == 0 && end == s.size()) return s;
    return s.substr(begin, end - begin);
}

inline bool IsValidAngle(int angle) {
    return angle >= kMinAngle && angle <= kMaxAngle;
}

inline bool IsValidRpm(int rpm) {
    return rpm >= kMinRpm && rpm <= kMaxRpm;
}

// 方向只允许 -1 / +1；与历史接口兼容，0 按 +1 处理
inline int NormalizeDirection(int direction) {
    return direction < 0 ? -1 : 1;
}

// 预设名称：去除首尾空白后 1-15 字节，不含控制字符
inline bool IsValidPresetName(const std::string& raw_name) {
    const std::string name = Trim(raw_name);
    if (name.size() < kMinPresetNameLen || name.size() > kMaxPresetNameLen) return false;
    for (unsigned char c : name) {
        if (c < 0x20 || c == 0x7F) return false;
    }
    return true;
}

inline bool IsValidWakeThreshold(int threshold) {
    return threshold >= kMinWakeThreshold && threshold <= kMaxWakeThreshold;
}

inline bool IsValidTrackAction(int action) {
    return action == kTrackOff || action == kTrackOn;
}

inline bool IsValidKpX10(int kp_x10) {
    return kp_x10 >= kMinKpX10 && kp_x10 <= kMaxKpX10;
}

inline bool IsValidKpX100(int kp_x100) {
    return kp_x100 >= kMinKpX100 && kp_x100 <= kMaxKpX100;
}

inline bool IsValidGainX100(int gain_x100) {
    return gain_x100 >= kMinGainX100 && gain_x100 <= kMaxGainX100;
}

// 二次确认词：允许前后空白，兼容语音/客户端多带的空格
inline bool IsConfirmed(const std::string& raw) {
    return Trim(raw) == "确认";
}

inline bool HasControlChars(const std::string& s) {
    for (unsigned char c : s) {
        if (c < 0x20 || c == 0x7F) return true;
    }
    return false;
}

// 简单的调用冷却器：用于昂贵/独占动作的防抖，避免模型高频重复触发
class Cooldown {
public:
    explicit Cooldown(uint32_t interval_ms = 0) : interval_ms_(interval_ms) {}

    void SetIntervalMs(uint32_t interval_ms) { interval_ms_ = interval_ms; }
    void Reset() { last_ms_ = 0; has_last_ = false; }

    bool HasLast() const { return has_last_; }

    // 距下一次允许调用还需等待的毫秒数；已就绪返回 0
    uint32_t RemainingMs(uint64_t now_ms) const {
        if (!has_last_ || interval_ms_ == 0 || now_ms >= last_ms_) {
            if (!has_last_ || interval_ms_ == 0) return 0;
            if (now_ms - last_ms_ >= interval_ms_) return 0;
            return static_cast<uint32_t>(interval_ms_ - (now_ms - last_ms_));
        }
        // now_ms 回绕（如测试或系统异常）按已就绪处理
        return 0;
    }

    // 尝试占用冷却窗口：通过则记录当前时间并返回 true
    bool TryAcquire(uint64_t now_ms) {
        if (RemainingMs(now_ms) != 0) return false;
        last_ms_ = now_ms;
        has_last_ = true;
        return true;
    }

private:
    uint32_t interval_ms_ = 0;
    uint64_t last_ms_ = 0;
    bool has_last_ = false;
};

}  // namespace mcp_logic

#endif // ESP_550W_MCP_LOGIC_H
