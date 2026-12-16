// ============================================================================
// 文件：gimbal_pid.cc
// 模块：人形追踪 —— PID 云台控制实现
// ============================================================================
#include "gimbal_pid.h"
#include "config.h"
#include <cmath>

GimbalPid::GimbalPid()
    : kp_(TRACK_PID_KP), ki_(TRACK_PID_KI), kd_(TRACK_PID_KD),
      deadzone_(TRACK_PID_DEADZONE) {}

void GimbalPid::Reset() {
    integral_x_ = integral_y_ = 0.0f;
    prev_ex_ = prev_ey_ = 0.0f;
}

void GimbalPid::SetGains(float kp, float ki, float kd) {
    kp_ = kp; ki_ = ki; kd_ = kd;
}

void GimbalPid::SetDeadzone(float dz) {
    if (dz < 0) dz = 0;
    if (dz > 0.3f) dz = 0.3f;
    deadzone_ = dz;
}

float GimbalPid::ComputeAxis(float err, float& integral, float& prev) {
    // 死区内不动作：中心附近的小误差不值得转动步进电机
    if (std::fabs(err) < deadzone_) {
        integral *= 0.9f;   // 缓慢泄放积分，防止退出死区时突变
        prev = err;
        return 0.0f;
    }

    // 积分项（带限幅，防 windup）
    integral += err;
    if (integral > TRACK_PID_I_MAX) integral = TRACK_PID_I_MAX;
    if (integral < -TRACK_PID_I_MAX) integral = -TRACK_PID_I_MAX;

    // 微分项：本帧误差 - 上帧误差（抑制过冲）
    float derivative = err - prev;
    prev = err;

    float out = kp_ * err + ki_ * integral + kd_ * derivative;

    // 输出限幅：单次转动不超过 OUT_MAX 度
    if (out > TRACK_PID_OUT_MAX) out = TRACK_PID_OUT_MAX;
    if (out < -TRACK_PID_OUT_MAX) out = -TRACK_PID_OUT_MAX;
    return out;
}

PidOutput GimbalPid::Compute(const TrackResult& target) {
    PidOutput out{0.0f, 0.0f, false};
    if (!target.valid) {
        Reset();
        return out;
    }

    // 误差 = 目标中心 - 画面中心（0.5）
    float ex = target.cx - 0.5f;
    float ey = target.cy - 0.5f;

    float h = ComputeAxis(ex, integral_x_, prev_ex_);
    float v = ComputeAxis(ey, integral_y_, prev_ey_);

    // 应用轴向符号（适配电机相序/安装方向）
    out.h_deg = h * h_sign_;
    out.v_deg = v * v_sign_;
    out.move = (std::fabs(h) > 0.0f) || (std::fabs(v) > 0.0f);
    return out;
}
