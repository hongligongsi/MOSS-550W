// ============================================================================
// 文件：gimbal_pid.h
// 模块：人形追踪 —— PID 云台控制器
// 职责：把"目标中心相对画面中心的误差"转换成步进电机的角度增量，
//       实现带死区、带微分阻尼的闭环追踪，避免抖动与过冲。
// 依据：经典 PID 控制；对接本项目 StepperMotor::RotateToAngles() 绝对角度接口。
// 依赖：person_tracker.h、stepper_motor.h。
// ============================================================================
#ifndef GIMBAL_PID_H
#define GIMBAL_PID_H

#include "person_tracker.h"
#include <cstdint>

// ---- PID 输出：两轴的角度增量（度）----
struct PidOutput {
    float h_deg;   // 水平轴角度增量（正/负表示方向）
    float v_deg;   // 垂直轴角度增量
    bool  move;    // 是否超过死区、需要转动
};

// ============================================================================
// GimbalPid —— 双轴 PID 控制器（无状态外部依赖，纯计算）
// ----------------------------------------------------------------------------
// 误差定义：
//   ex = (目标中心 x - 0.5)  → [-0.5, 0.5]，人偏右为正
//   ey = (目标中心 y - 0.5)  → [-0.5, 0.5]，人偏下为正
// 控制律：
//   out = Kp*e + Ki*∫e + Kd*(e - e_prev)
//   - 死区：|e| < deadzone 时输出 0，防止中心附近来回抖
//   - 积分限幅：防积分饱和（windup）
//   - 输出限幅：单次最多转 OUT_MAX 度，防止大跨度猛转
// 方向映射：步进电机的正负方向由硬件相序决定，通过 axis_sign 配置适配。
// ============================================================================
class GimbalPid {
public:
    GimbalPid();

    // 计算一帧的 PID 输出。target 来自 PersonTracker。
    PidOutput Compute(const TrackResult& target);

    // 复位积分与上一帧误差（目标丢失/重启时调用）
    void Reset();

    // 运行时可调参数
    void SetGains(float kp, float ki, float kd);
    void SetDeadzone(float dz);
    void SetAxisSign(int h, int v) { h_sign_ = h; v_sign_ = v; }

    // 读取当前参数（供后台展示）
    float kp() const { return kp_; }
    float ki() const { return ki_; }
    float kd() const { return kd_; }
    float deadzone() const { return deadzone_; }

private:
    float kp_, ki_, kd_;
    float deadzone_;
    float integral_x_ = 0.0f, integral_y_ = 0.0f;
    float prev_ex_ = 0.0f, prev_ey_ = 0.0f;
    int h_sign_ = 1, v_sign_ = 1;   // 轴向符号，适配电机相序

    // 单轴 PID 计算（含限幅）
    float ComputeAxis(float err, float& integral, float& prev);
};

#endif // GIMBAL_PID_H
