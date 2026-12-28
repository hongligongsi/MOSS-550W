// ============================================================================
// 文件：net_config_logic.h
// 模块：时间 / 屏幕 / MQTT 配置的纯逻辑校验（无 ESP-IDF 依赖）
// 职责：集中定义时区、NTP 主机名、POSIX TZ 字符串、OLED 方向与熄屏时长、
//       MQTT broker/客户端 ID/Discovery 前缀的合法范围与格式化规则，
//       供固件与主机单元测试共用，避免前后端/文档口径不一致。
// 依赖：仅 C++ 标准库。
// ============================================================================
#ifndef NET_CONFIG_LOGIC_H
#define NET_CONFIG_LOGIC_H

#include <cstdint>
#include <cstdio>
#include <string>

namespace time_logic {

constexpr int kMinTzOffsetMin = -12 * 60;   // UTC-12:00
constexpr int kMaxTzOffsetMin = 14 * 60;    // UTC+14:00
constexpr int kDefaultTzOffsetMin = 480;    // UTC+8 北京/上海
constexpr const char* kDefaultNtpServer = "ntp.aliyun.com";

inline bool IsValidTzOffset(int minutes) {
    return minutes >= kMinTzOffsetMin && minutes <= kMaxTzOffsetMin;
}

// NTP 服务器：主机名或 IPv4，长度 1..63，只允许字母数字 . - _
inline bool IsValidNtpServer(const std::string& host) {
    if (host.empty() || host.size() > 63) return false;
    if (host.front() == '.' || host.back() == '.') return false;
    if (host.front() == '-' || host.back() == '-') return false;
    for (char c : host) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}

// 把分钟偏移转成 POSIX TZ 字符串（符号与 UTC 偏移相反：UTC+8 => "UTC-8"）
inline std::string BuildPosixTz(int offset_min) {
    if (offset_min == 0) return std::string("UTC0");
    const char sign = offset_min > 0 ? '-' : '+';
    const int abs_min = offset_min > 0 ? offset_min : -offset_min;
    char buf[24];
    if (abs_min % 60 == 0) {
        std::snprintf(buf, sizeof(buf), "UTC%c%d", sign, abs_min / 60);
    } else {
        std::snprintf(buf, sizeof(buf), "UTC%c%d:%02d", sign, abs_min / 60, abs_min % 60);
    }
    return std::string(buf);
}

}  // namespace time_logic

namespace display_logic {

// 四档屏幕方向（与官方内测版枚举一致）：
//   0 = 竖屏（逻辑画布 64×128，顺时针旋转 90° 写入 128×64 显存）
//   1 = 横屏（逻辑画布 128×64，默认）
//   2 = 竖屏翻转 180°（逻辑画布 64×128，逆时针旋转 90°）
//   3 = 横屏翻转 180°（逻辑画布 128×64，硬件段/COM 同时翻转）
// 默认保持横屏（1），兼容现有外壳装配与旧版默认显示；可在后台切到竖屏。
constexpr int kOrientPortrait = 0;       // 竖屏
constexpr int kOrientLandscape = 1;      // 横屏（默认）
constexpr int kOrientPortraitFlip = 2;   // 竖屏翻转 180°
constexpr int kOrientLandscapeFlip = 3;  // 横屏翻转 180°
constexpr int kDefaultOrientation = kOrientLandscape;
constexpr int kDefaultIdleSec = 30; // 无操作 30s 熄屏
constexpr int kMinIdleSec = 5;      // 非 0 时最短 5s
constexpr int kMaxIdleSec = 3600;   // 最长 1h
constexpr int kNeverIdleSec = 0;    // 0 = 常亮不熄屏

inline bool IsValidOrientation(int mode) {
    return mode >= kOrientPortrait && mode <= kOrientLandscapeFlip;
}

inline bool IsValidIdleTimeout(int sec) {
    return sec == kNeverIdleSec || (sec >= kMinIdleSec && sec <= kMaxIdleSec);
}

inline const char* OrientationName(int mode) {
    switch (mode) {
        case kOrientPortrait:      return "portrait";
        case kOrientLandscape:     return "landscape";
        case kOrientPortraitFlip:  return "portrait_flip";
        case kOrientLandscapeFlip: return "landscape_flip";
        default:                   return "unknown";
    }
}

// 中文展示名（后台 / 状态 JSON 可读输出）
inline const char* OrientationLabel(int mode) {
    switch (mode) {
        case kOrientPortrait:      return "竖屏";
        case kOrientLandscape:     return "横屏";
        case kOrientPortraitFlip:  return "竖屏翻转 180°";
        case kOrientLandscapeFlip: return "横屏翻转 180°";
        default:                   return "未知";
    }
}

// 是否竖屏逻辑画布（宽 64 高 128）；竖屏方向由软件旋转映射到显存
inline bool IsPortrait(int mode) {
    return mode == kOrientPortrait || mode == kOrientPortraitFlip;
}

// 方向 -> SSD1306 硬件 mirror_x/mirror_y：
// 只有「横屏翻转 180°」使用硬件双镜像；竖屏两档由软件旋转完成方向，
// 硬件镜像保持关闭，避免和软件旋转叠加产生错位。
inline void OrientationToMirror(int mode, bool& mirror_x, bool& mirror_y) {
    const bool flip = (mode == kOrientLandscapeFlip);
    mirror_x = flip;
    mirror_y = flip;
}

// 硬件镜像位 -> 方向：非对称镜像属旧版遗留，统一归并为横屏系列
inline int MirrorToOrientation(bool mirror_x, bool mirror_y) {
    return (mirror_x || mirror_y) ? kOrientLandscapeFlip : kOrientLandscape;
}

}  // namespace display_logic

namespace mqtt_logic {

constexpr uint16_t kDefaultPort = 1883;
constexpr const char* kDefaultDiscoveryPrefix = "homeassistant";
constexpr const char* kDefaultBasePrefix = "moss550w";
constexpr size_t kMaxHost = 64;
constexpr size_t kMaxUsername = 32;
constexpr size_t kMaxPassword = 64;
constexpr size_t kMaxClientId = 32;
constexpr size_t kMaxDiscoveryPrefix = 32;

inline bool IsValidHost(const std::string& host) {
    if (host.size() > kMaxHost) return false;
    for (char c : host) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}

inline bool IsValidPort(int port) {
    return port >= 1 && port <= 65535;
}

inline bool IsValidUsername(const std::string& user) {
    if (user.size() > kMaxUsername) return false;
    for (char c : user) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) return false;
    }
    return true;
}

inline bool IsValidPassword(const std::string& pass) {
    if (pass.size() > kMaxPassword) return false;
    for (char c : pass) {
        if (c == '\r' || c == '\n' || c == 0) return false;
    }
    return true;
}

inline bool IsValidClientId(const std::string& id) {
    if (id.empty()) return true;   // 空 = 按 MAC 自动生成
    if (id.size() > kMaxClientId) return false;
    for (char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

inline bool IsValidDiscoveryPrefix(const std::string& prefix) {
    if (prefix.empty() || prefix.size() > kMaxDiscoveryPrefix) return false;
    if (prefix.front() == '/' || prefix.back() == '/') return false;
    if (prefix.find("//") != std::string::npos) return false;
    for (char c : prefix) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '/';
        if (!ok) return false;
    }
    return true;
}

// 按 MAC 后 3 字节生成稳定节点名，如 moss550w_a1b2c3（同时用作 HA device id）
inline std::string BaseTopic(const uint8_t mac[6]) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%s_%02x%02x%02x", kDefaultBasePrefix,
                  mac[3], mac[4], mac[5]);
    return std::string(buf);
}

inline std::string DefaultClientId(const uint8_t mac[6]) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%s-%02x%02x%02x", kDefaultBasePrefix,
                  mac[3], mac[4], mac[5]);
    return std::string(buf);
}

}  // namespace mqtt_logic

#endif  // NET_CONFIG_LOGIC_H
