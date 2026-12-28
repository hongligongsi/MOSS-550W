// ============================================================================
// 文件：skyeye_presets.h
// 模块：天眼五档清晰度预设（纯逻辑，可主机单测）
// 职责：定义官方五档清晰度（极速 / 流畅 / 跟随同档 / 高清 / 超清）的
//       分辨率、帧率、JPEG 画质映射与名称解析，供推流服务、后台与 MCP 共用。
// 依据：官方内测更新说明「天眼图传新增五档清晰度（极速 / 流畅 / 跟随同档 /
//       高清 / 超清），随时切换」；参数范围沿用 camera_limits.h 的合法边界。
// 依赖：camera_limits.h（分辨率/帧率/画质边界）；仅 C++ 标准库。
// 注意：
//   - 档位 2「跟随同档」不使用本表数值，而是实时跟随 CameraConfig 的
//     分辨率/帧率/画质设置（resolution=-1 表示跟随）；
//   - 修改任何档位参数后务必同步 wiki/SkyEye-Streaming.md；
//   - 枚举值与 Web/MCP 的整数入参一一对应，禁止调整顺序。
// ============================================================================
#ifndef ESP_550W_SKYEYE_PRESETS_H
#define ESP_550W_SKYEYE_PRESETS_H

#include "camera_limits.h"

#include <cstdint>
#include <string>

namespace skyeye_presets {

// 档位枚举（顺序固定，对应 API/MCP 的 level=0..4）
enum class Preset : int {
    Fast   = 0,  // 极速：QVGA + 高帧率，带宽最低
    Smooth = 1,  // 流畅：VGA + 15fps，日常观看均衡
    Follow = 2,  // 跟随同档：直接采用「摄像头配置」的当前参数
    Hd     = 3,  // 高清：SVGA + 高画质
    Ultra  = 4,  // 超清：720p + 最高画质（带宽最高）
};

constexpr int kPresetCount = 5;
constexpr int kDefaultPreset = static_cast<int>(Preset::Smooth);
constexpr int kFollow = -1;   // 预设表中表示「跟随 CameraConfig」

// 单个档位的完整规格；resolution/quality 为 kFollow 时忽略数值并跟随配置
struct PresetSpec {
    int         id;          // 0..4
    const char* key;         // ASCII 键：fast / smooth / follow / hd / ultra
    const char* label;       // 中文展示名：极速 / 流畅 / 跟随同档 / 高清 / 超清
    int         resolution;  // camera_limits::Resolution 数值或 kFollow
    int         fps;         // 5..25；Follow 时忽略
    int         quality;     // 4..32（越小越清晰）或 kFollow
};

// 五档预设表（与官方命名一一对应，数值为复刻固件实测均衡取值）
inline const PresetSpec& Spec(int id) {
    static const PresetSpec kSpecs[kPresetCount] = {
        // id, key,       label,             res,         fps, quality
        { 0, "fast",   "极速",              0 /*qvga*/,  20,  24 },
        { 1, "smooth", "流畅",              1 /*vga*/,   15,  18 },
        { 2, "follow", "跟随同档",          kFollow,     0,   kFollow },
        { 3, "hd",     "高清",              2 /*svga*/,  12,  13 },
        { 4, "ultra",  "超清",              3 /*hd*/,     8,  10 },
    };
    const int idx = (id >= 0 && id < kPresetCount) ? id : kDefaultPreset;
    return kSpecs[idx];
}

inline bool IsValid(int id) { return id >= 0 && id < kPresetCount; }

inline const char* Key(int id) { return Spec(id).key; }
inline const char* Label(int id) { return Spec(id).label; }

// 实际生效参数（解析「跟随同档」后）
struct Effective {
    int resolution = 1;
    int fps = 10;
    int quality = 16;
};

// 结合当前摄像头配置计算某档位实际生效参数；越界由 camera_limits::Clamp 兜底
inline Effective Resolve(int preset_id, const camera_limits::Settings& base) {
    const PresetSpec& sp = Spec(preset_id);
    Effective e;
    if (sp.resolution == kFollow || sp.quality == kFollow) {
        e.resolution = base.resolution;
        e.fps = base.fps;
        e.quality = base.quality;
    } else {
        e.resolution = sp.resolution;
        e.fps = sp.fps;
        e.quality = sp.quality;
    }
    e.resolution = camera_limits::ClampInt(e.resolution, 0, 3);
    e.fps = camera_limits::ClampInt(e.fps, camera_limits::kMinFps, camera_limits::kMaxFps);
    e.quality = camera_limits::ClampInt(e.quality, camera_limits::kMinQuality,
                                        camera_limits::kMaxQuality);
    return e;
}

// 解析档位名：接受 ASCII 键（大小写不敏感）或数字字符串 "0".."4"；
// 也兼容中文展示名（极速/流畅/跟随同档/高清/超清）
inline bool Parse(const std::string& name, int& out) {
    std::string lower;
    lower.reserve(name.size());
    for (char c : name) {
        lower.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
    }
    for (int i = 0; i < kPresetCount; ++i) {
        if (lower == Spec(i).key) { out = i; return true; }
    }
    if (lower.size() == 1 && lower[0] >= '0' && lower[0] <= '4') {
        out = lower[0] - '0';
        return true;
    }
    // 中文名直接比较（源码为 UTF-8）
    for (int i = 0; i < kPresetCount; ++i) {
        if (name == Spec(i).label) { out = i; return true; }
    }
    // 常见别名
    if (lower == "auto" || lower == "same") { out = static_cast<int>(Preset::Follow); return true; }
    if (lower == "high") { out = static_cast<int>(Preset::Hd); return true; }
    if (lower == "full" || lower == "fhd") { out = static_cast<int>(Preset::Ultra); return true; }
    return false;
}

// 输出 JSON 数组，供 /status 或后台展示：
// [{"id":0,"key":"fast","label":"极速"},...]
inline std::string ListJson() {
    std::string out = "[";
    for (int i = 0; i < kPresetCount; ++i) {
        if (i > 0) out += ",";
        out += "{\"id\":" + std::to_string(i) + ",\"key\":\"";
        out += Spec(i).key;
        out += "\",\"label\":\"";
        out += Spec(i).label;
        out += "\"}";
    }
    out += "]";
    return out;
}

}  // namespace skyeye_presets

#endif  // ESP_550W_SKYEYE_PRESETS_H
