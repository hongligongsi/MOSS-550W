// ============================================================================
// 文件：camera_limits.h
// 模块：摄像头可配置参数的范围约束与名称解析（纯逻辑，可主机单测）
// 职责：定义分辨率枚举、帧率/画质边界，提供钳位与名称解析函数。
// 依据：OV2640 常用档位 QVGA/VGA/SVGA/HD；推流帧率 5~25fps；画质 4~32（越小越清晰）。
// 依赖：仅 C++ 标准库。
// ============================================================================
#ifndef ESP_550W_CAMERA_LIMITS_H
#define ESP_550W_CAMERA_LIMITS_H

#include <cstdlib>
#include <string>

namespace camera_limits {

// 分辨率枚举（与 ESP32-CAM framesize_t 的映射放在 camera_config.cc）
enum class Resolution : int {
    Qvga = 0,   // 320x240
    Vga  = 1,   // 640x480（默认）
    Svga = 2,   // 800x600
    Hd   = 3,   // 1280x720
};

constexpr int kMinFps = 5;
constexpr int kMaxFps = 25;
constexpr int kDefaultFps = 10;

constexpr int kMinQuality = 4;
constexpr int kMaxQuality = 32;
constexpr int kDefaultQuality = 16;

struct Settings {
    int resolution = static_cast<int>(Resolution::Vga);
    int fps = kDefaultFps;
    int quality = kDefaultQuality;
};

inline int ClampInt(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

inline Settings Clamp(Settings s) {
    s.resolution = ClampInt(s.resolution, 0, 3);
    s.fps = ClampInt(s.fps, kMinFps, kMaxFps);
    s.quality = ClampInt(s.quality, kMinQuality, kMaxQuality);
    return s;
}

inline const char* ResolutionName(int r) {
    switch (r) {
        case 0: return "qvga";
        case 1: return "vga";
        case 2: return "svga";
        case 3: return "hd";
        default: return "vga";
    }
}

inline int ResolutionWidth(int r) {
    switch (r) {
        case 0: return 320;
        case 1: return 640;
        case 2: return 800;
        case 3: return 1280;
        default: return 640;
    }
}

inline int ResolutionHeight(int r) {
    switch (r) {
        case 0: return 240;
        case 1: return 480;
        case 2: return 600;
        case 3: return 720;
        default: return 480;
    }
}

// 解析分辨率名称；接受 "qvga"/"vga"/"svga"/"hd"（大小写不敏感），成功返回 true
inline bool ParseResolutionName(const std::string& name, int& out) {
    std::string lower;
    lower.reserve(name.size());
    for (char c : name) {
        lower.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
    }
    if (lower == "qvga") { out = 0; return true; }
    if (lower == "vga")  { out = 1; return true; }
    if (lower == "svga") { out = 2; return true; }
    if (lower == "hd" || lower == "720p") { out = 3; return true; }
    return false;
}

// 帧率换算为推流最小帧间隔（毫秒），已钳位
inline int FpsToIntervalMs(int fps) {
    fps = ClampInt(fps, kMinFps, kMaxFps);
    return 1000 / fps;
}

}  // namespace camera_limits

#endif // ESP_550W_CAMERA_LIMITS_H
