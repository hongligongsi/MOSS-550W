// ============================================================================
// 文件：motor_logic.h
// 模块：步进电机角度/步数换算（纯逻辑，可主机单测）
// 职责：24BYJ48 步数换算、拍间隔计算、姿态预设的相对角度归一化。
// 依据：每圈 4096 拍、转速 1~15 RPM；反编译 rotateAngle。
// 依赖：仅 C++ 标准库。
// ============================================================================
#ifndef ESP_550W_MOTOR_LOGIC_H
#define ESP_550W_MOTOR_LOGIC_H

#include <cmath>
#include <cstdint>

namespace motor_logic {

constexpr int kStepsPerRevolution = 4096;  // 24BYJ48 每圈拍数
constexpr int kMinRpm = 1;
constexpr int kMaxRpm = 15;
constexpr int kMinAngle = 1;
constexpr int kMaxAngle = 360;

// 角度→拍数（角度钳位到 1..360，至少 1 拍）
inline int AngleToSteps(int angle) {
    if (angle < kMinAngle) angle = kMinAngle;
    if (angle > kMaxAngle) angle = kMaxAngle;
    int steps = angle * kStepsPerRevolution / 360;
    return steps > 0 ? steps : 1;
}

// 拍间隔（微秒）：60s / (rpm * 4096)，并限制在 100us~100000us
inline uint32_t StepIntervalUs(int rpm) {
    if (rpm < kMinRpm) rpm = kMinRpm;
    if (rpm > kMaxRpm) rpm = kMaxRpm;
    uint32_t us = 60000000UL / (static_cast<uint32_t>(rpm) * kStepsPerRevolution);
    if (us < 100) us = 100;
    if (us > 100000) us = 100000;
    return us;
}

// 拍数→角度增量（带方向）
inline float StepsToAngle(int steps, int direction) {
    float deg = static_cast<float>(steps) * 360.0f / static_cast<float>(kStepsPerRevolution);
    return direction < 0 ? -deg : deg;
}

// 姿态预设：把当前角度到目标角度的差值归一化到 [-180, 180]
// 返回整度数（四舍五入）；0 表示已在目标位置附近
inline int NormalizeDeltaDegrees(float from, float to) {
    float d = to - from;
    while (d > 180.0f) d -= 360.0f;
    while (d < -180.0f) d += 360.0f;
    return static_cast<int>(d >= 0.0f ? (d + 0.5f) : (d - 0.5f));
}

}  // namespace motor_logic

#endif // ESP_550W_MOTOR_LOGIC_H
