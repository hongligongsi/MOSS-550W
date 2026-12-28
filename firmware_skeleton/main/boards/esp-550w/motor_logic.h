// ============================================================================
// 文件：motor_logic.h
// 模块：步进电机角度/步数换算（纯逻辑，可主机单测）
// 职责：24BYJ48 步数换算、拍间隔计算、姿态预设相对角度归一化，以及
//       浮点步数残留、平滑启停拍间隔、垂直 ±90° 软限位与对准停转阈值。
// 依据：每圈 4096 拍、转速 1~15 RPM；反编译 rotateAngle；
//       官方内测更新说明「转动增量浮点控制 / 垂直 ±90° 软件限位 /
//       平滑启动停止 / 双轴对准后自动停止空转（阈值可调）」。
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

// 垂直方向相对复位基准点的软限位（±90°，防止机构转坏）
constexpr float kVerticalLimitDeg = 90.0f;
// 平滑启停曲线参数：每段最大加减速拍数、起止段最慢拍间隔倍率
constexpr int   kRampMaxSteps = 96;
constexpr float kRampSlowFactor = 2.2f;
// 对准停转阈值（度）：两轴误差均不超过该值即视为对准并断电，允许后台调整
constexpr float kMinAlignThresholdDeg = 0.05f;
constexpr float kMaxAlignThresholdDeg = 2.0f;
constexpr float kDefaultAlignThresholdDeg = 0.25f;

// 角度→拍数（角度钳位到 1..360，至少 1 拍）
inline int AngleToSteps(int angle) {
    if (angle < kMinAngle) angle = kMinAngle;
    if (angle > kMaxAngle) angle = kMaxAngle;
    int steps = angle * kStepsPerRevolution / 360;
    return steps > 0 ? steps : 1;
}

// 角度→浮点拍数（不做取整，不钳位；用于精细增量与残留拍累积）
inline float DegreesToStepsFloat(float degrees) {
    return degrees * static_cast<float>(kStepsPerRevolution) / 360.0f;
}

// 浮点拍数→角度增量
inline float StepsToDegreesFloat(float steps) {
    return steps * 360.0f / static_cast<float>(kStepsPerRevolution);
}

// 浮点拍数残留处理：把 delta_steps 与上周期残留相加，拆成「整拍 + 新残留」。
// 避免每帧四舍五入导致的小角度累积丢步（例如 0.1° 连续指令每帧都被舍掉）。
struct StepSplit {
    int   steps = 0;       // 实际要发的整拍数（非负）
    float residual = 0.0f; // 剩余不足一拍的拍数（同号，范围 (-1,1)）
};
inline StepSplit SplitSteps(float delta_steps, float residual) {
    StepSplit out;
    const float total = delta_steps + residual;
    const float abs_total = std::fabs(total);
    const int whole = static_cast<int>(abs_total);        // 向零取整
    out.steps = whole;
    out.residual = total - (total >= 0.0f ? static_cast<float>(whole)
                                          : -static_cast<float>(whole));
    return out;
}

// 垂直轴目标角限位：以复位基准点为中心 ±90°；水平轴原样返回
inline float ClampAxisTarget(int axis, float target_deg, float reset_base_v_deg) {
    if (axis != 1) return target_deg;
    const float lo = reset_base_v_deg - kVerticalLimitDeg;
    const float hi = reset_base_v_deg + kVerticalLimitDeg;
    if (target_deg < lo) return lo;
    if (target_deg > hi) return hi;
    return target_deg;
}

// 对准阈值合法性/钳位
inline float ClampAlignThreshold(float deg) {
    if (!(deg >= kMinAlignThresholdDeg)) return kMinAlignThresholdDeg;  // 同时挡 NaN
    if (deg > kMaxAlignThresholdDeg) return kMaxAlignThresholdDeg;
    return deg;
}

// 是否已对准（误差绝对值 ≤ 阈值）
inline bool IsAligned(float delta_deg, float threshold_deg) {
    return std::fabs(delta_deg) <= threshold_deg;
}

// 按基准拍间隔和转速估算平滑启停的加减速段长度
inline int RampStepsForTotal(int total_steps) {
    if (total_steps <= 0) return 0;
    const int by_fraction = total_steps / 4;   // 至少 25% 用于缓启缓停
    int ramp = by_fraction > kRampMaxSteps ? kRampMaxSteps : by_fraction;
    return ramp < 0 ? 0 : ramp;
}

// 平滑启停：done_steps 为已经发出的拍数（0-based 当前拍前）。
// 两端（前 ramp 拍与后 ramp 拍）按余弦曲线拉长拍间隔，中间保持基准间隔。
// 这样电机从静止逐拍加速、接近目标逐拍减速，减小丢步与机械冲击。
inline uint32_t RampStepIntervalUs(uint32_t base_us, int done_steps,
                                   int total_steps, int ramp_steps) {
    if (total_steps <= 1 || ramp_steps <= 0) return base_us;
    if (done_steps < 0) done_steps = 0;
    if (done_steps >= total_steps) return base_us;
    const int to_end = total_steps - 1 - done_steps;
    const int edge = done_steps < to_end ? done_steps : to_end;
    if (edge >= ramp_steps) return base_us;
    // frac: 0（最边缘）→ 1（进入匀速段）
    const float frac = static_cast<float>(edge + 1) / static_cast<float>(ramp_steps);
    // 1 - cos 曲线：边缘处间隔最长，向匀速段平滑收敛
    const float ease = 0.5f - 0.5f * std::cos(frac * 3.14159265f);
    const float slow = kRampSlowFactor - (kRampSlowFactor - 1.0f) * ease;
    uint32_t us = static_cast<uint32_t>(static_cast<float>(base_us) * slow + 0.5f);
    if (us < 100) us = 100;
    if (us > 100000) us = 100000;
    return us;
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
