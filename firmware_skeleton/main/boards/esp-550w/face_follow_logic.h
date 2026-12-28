// ============================================================================
// 文件：face_follow_logic.h
// 模块：人脸跟随参数与协议常量（纯逻辑，可主机单测）
// 职责：定义 PC 端人脸跟随服务端口、协议版本、可保存跟随参数及合法范围、
//       丢脸缓停计数、归一化坐标钳位等，供设备端服务、后台与 MCP 共用。
// 依据：官方内测更新说明「人脸跟随（PC 识别回传坐标，moss-follow.local:18180）」；
//       参数默认值参考官方定稿参数（Kp/Kd 大、单拍转角小、丢脸 4~10 帧缓慢停止），
//       按本固件 GimbalPid 的量纲换算为等效值。
// 依赖：仅 C++ 标准库。
// 注意：
//   - 参数通过 NVS 持久化到 moss_face 命名空间，并带版本号 config_ver；
//     固件升级后若版本号不同，旧参数自动重置为新的定稿默认值（符合官方说明）；
//   - 修改默认值必须同步 bump kConfigVersion 并更新 wiki/Face-Follow.md。
// ============================================================================
#ifndef ESP_550W_FACE_FOLLOW_LOGIC_H
#define ESP_550W_FACE_FOLLOW_LOGIC_H

#include <cmath>
#include <cstdint>

namespace face_follow_logic {

// PC 端默认连接地址：moss-follow.local:18180
constexpr int kPort = 18180;
constexpr int kProtocolVersion = 1;
// 配置版本：变更默认参数时 +1，设备检测到旧版本自动升级为默认值
constexpr int kConfigVersion = 1;

// 丢脸后保持的最后帧数范围（4~10 帧后停止跟随、保持当前位置）
constexpr int kMinLostFrames = 4;
constexpr int kMaxLostFrames = 10;
constexpr int kDefaultLostFrames = 6;
// 预览帧率（设备 -> PC 回传 JPEG）
constexpr int kMinPreviewFps = 1;
constexpr int kMaxPreviewFps = 10;
constexpr int kDefaultPreviewFps = 5;

// 可保存到设备的跟随参数（与官方「跟随参数可保存到设备」对应）
struct Params {
    float kp = 2.40f;            // 比例系数 [1/s]，官方 Kp=18 量纲换算后的等效值
    float ki = 0.10f;            // 积分系数 [1/s²]
    float kd = 0.16f;            // 微分系数 [s]
    float deadzone = 0.04f;      // 中心死区（归一化误差）
    float max_rate_dps = 60.0f;  // 最大角速度指令（度/秒）
    float max_step_deg = 8.0f;   // 单帧最大转角（度），官方每拍 2.0° 的平滑等效
    float limit_pan_deg = 120.0f;// 水平软限位（相对起点 ±度）
    float limit_tilt_deg = 90.0f;// 垂直软限位（相对起点 ±度，官方 ±90°）
    int   lost_frames = kDefaultLostFrames;
    int   preview_fps = kDefaultPreviewFps;
    bool  tilt_enabled = true;
    bool  mirror = false;        // 预览镜像开关（仅影响展示，不影响坐标）
};

inline Params Defaults() { return Params{}; }

inline float ClampFloat(float v, float lo, float hi) {
    if (!(v >= lo)) return lo;   // 同时挡 NaN
    if (v > hi) return hi;
    return v;
}

// 把任意输入钳位到合法范围，保证运行时参数永远安全
inline Params Clamp(Params p) {
    p.kp = ClampFloat(p.kp, 0.1f, 8.0f);
    p.ki = ClampFloat(p.ki, 0.0f, 2.0f);
    p.kd = ClampFloat(p.kd, 0.0f, 2.0f);
    p.deadzone = ClampFloat(p.deadzone, 0.0f, 0.25f);
    p.max_rate_dps = ClampFloat(p.max_rate_dps, 5.0f, 180.0f);
    p.max_step_deg = ClampFloat(p.max_step_deg, 0.25f, 15.0f);
    p.limit_pan_deg = ClampFloat(p.limit_pan_deg, 10.0f, 180.0f);
    p.limit_tilt_deg = ClampFloat(p.limit_tilt_deg, 10.0f, 90.0f);
    if (p.lost_frames < kMinLostFrames) p.lost_frames = kMinLostFrames;
    if (p.lost_frames > kMaxLostFrames) p.lost_frames = kMaxLostFrames;
    if (p.preview_fps < kMinPreviewFps) p.preview_fps = kMinPreviewFps;
    if (p.preview_fps > kMaxPreviewFps) p.preview_fps = kMaxPreviewFps;
    return p;
}

// 归一化坐标钳位：PC 端传回的人脸中心坐标必须在 [0,1]
inline bool IsValidNormalized(float v) {
    return v >= 0.0f && v <= 1.0f;
}

// 计算误差是否在死区内（返回 true 表示无需转动）
inline bool InDeadzone(float err, float deadzone) {
    return std::fabs(err) <= deadzone;
}

// 丢脸判定：连续丢失帧数超过阈值视为目标丢失（应缓停并复位 PID）
inline bool IsTargetLost(int missed_frames, int lost_frames) {
    return missed_frames >= (lost_frames > 0 ? lost_frames : kDefaultLostFrames);
}

}  // namespace face_follow_logic

#endif  // ESP_550W_FACE_FOLLOW_LOGIC_H
