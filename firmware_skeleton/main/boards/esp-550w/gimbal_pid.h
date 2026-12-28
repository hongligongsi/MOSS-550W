// ============================================================================
// 文件：gimbal_pid.h
// 模块：人形追踪 —— PID 云台闭环控制器
// 职责：
//   1) 把"目标中心相对画面中心的像素偏移"换算为"视线角误差（度）"；
//   2) 用带死区 / 抗积分饱和 / 微分低通的速度式 PID 求角速度指令（度/秒）；
//   3) 按帧周期 dt 积分成角度增量，叠加到"电机反馈的实际角度"上得到绝对目标角；
//   4) 做单帧步长限幅与相对原点的软限位，输出给 StepperMotor::RotateToAngles()。
// 依据：经典位置闭环 PID；OV2640 水平视场约 65°、垂直约 49°（VGA 4:3）。
// 依赖：person_tracker.h、config.h（增益与限幅参数）。
//
// 为什么是"闭环"：
//   - 反馈量来自 StepperMotor::GetAngles() 的真实累计角度，而不是命令值累加；
//     步进电机丢步、被 MCP/Web 手动转动、或上一帧尚未转完，下一帧都会按
//     实际角度重新计算误差，自动收敛。
//   - 目标角 = 当前实际角 + PID 输出增量，再经软限位钳制，天然不会积分跑飞。
//   - 输出限幅饱和时暂停积分（条件积分），防止目标离开画面后产生 windup。
// ============================================================================
#ifndef GIMBAL_PID_H
#define GIMBAL_PID_H

#include "person_tracker.h"
#include <cstdint>

// ---- 反馈输入：由 PersonTrack 每帧从步进电机读取 ----
struct PidInput {
    float cur_h_deg = 0.0f;        // 水平轴当前角度（相对追踪起点，度）
    float cur_v_deg = 0.0f;        // 垂直轴当前角度（相对追踪起点，度）
    float dt = 0.15f;              // 距上一控制帧的时间（秒）
    bool  tilt_enabled = true;     // 是否启用垂直轴跟随
};

// ---- 控制输出：角速度指令 + 单帧角度增量 + 绝对目标角 ----
struct PidOutput {
    float h_delta_deg = 0.0f;      // 本帧水平角度增量（已限幅，度）
    float v_delta_deg = 0.0f;
    float h_target_deg = 0.0f;     // 水平目标绝对角（相对追踪起点），给 RotateToAngles
    float v_target_deg = 0.0f;
    float h_rate_dps = 0.0f;       // 水平角速度指令（度/秒），供后台展示
    float v_rate_dps = 0.0f;
    float err_h_deg = 0.0f;        // 视线角误差（度）：正 = 目标在画面右侧/下方
    float err_v_deg = 0.0f;
    bool  move = false;            // 增量超过最小步进阈值，需要驱动电机
    bool  saturated_h = false;     // 水平轴速度指令触发限幅
    bool  saturated_v = false;
    bool  at_limit_h = false;      // 水平轴已顶到软限位
    bool  at_limit_v = false;
};

// ============================================================================
// GimbalPid —— 双轴闭环 PID 控制器（纯计算，无硬件依赖，可在主机单测）
// ----------------------------------------------------------------------------
// 控制律（单轴）：
//   e_deg = (目标中心 - 0.5) * FOV                 // 归一化偏移 → 视线角误差
//   u     = Kp*e + Ki*∫e dt + Kd*d(e_norm)/dt      // 角速度指令，度/秒
//   rate' = clamp(u, ±RATE_MAX)                    // 速度限幅 + 条件积分
//   Δθ    = clamp(rate' * dt, ±OUT_MAX)            // 单帧步长限幅
//   θ_tgt = clamp(θ_cur + Δθ, ±LIMIT)              // 相对起点软限位
// 参数单位：
//   Kp [1/s]：每度视线误差对应的角速度（度/秒）
//   Ki [1/s²]：误差累积项，默认较小以抑制步进电机过冲
//   Kd [s]：对归一化误差变化率做阻尼，经一阶低通滤波后再乘 FOV
// ============================================================================
class GimbalPid {
public:
    GimbalPid();

    // 计算一帧闭环输出。target 无效时自动复位并保持当前角度。
    PidOutput Compute(const TrackResult& target, const PidInput& in);

    // 复位积分、微分与上一帧误差（目标丢失 / 重新开启追踪时调用）
    void Reset();

    // 运行时调参（PersonTrack 每帧同步后台/MCP 下发的新参数）
    void SetGains(float kp, float ki, float kd);
    void SetDeadzone(float dz);
    void SetAxisSign(int h, int v) { h_sign_ = h < 0 ? -1 : 1; v_sign_ = v < 0 ? -1 : 1; }
    // 运行时覆盖限幅参数（人脸跟随按官方参数单独设定；人形追踪沿用 config.h）
    void SetLimits(float rate_max_dps, float out_max_deg, float min_step_deg,
                   float pan_limit_deg, float tilt_limit_deg);

    // 读取当前参数（供后台展示）
    float kp() const { return kp_; }
    float ki() const { return ki_; }
    float kd() const { return kd_; }
    float deadzone() const { return deadzone_; }

private:
    float kp_, ki_, kd_;
    float deadzone_;
    int   h_sign_ = 1, v_sign_ = 1;        // 轴向符号：适配电机相序/安装方向
    // 运行时限幅参数（默认取 config.h 人形追踪参数，可由 SetLimits 覆盖）
    float rate_max_ = 90.0f;               // 最大角速度指令（度/秒）
    float out_max_ = 12.0f;                // 单帧最大角度增量（度）
    float min_step_ = 0.25f;               // 小于该增量不驱动电机（度）
    float pan_limit_ = 120.0f;             // 水平软限位（±度）
    float tilt_limit_ = 45.0f;             // 垂直软限位（±度）

    // 每轴 PID 内部状态
    float integral_x_ = 0.0f, integral_y_ = 0.0f;   // 积分（度·秒）
    float prev_raw_x_ = 0.0f, prev_raw_y_ = 0.0f;   // 上一帧归一化误差
    float dfilt_x_ = 0.0f, dfilt_y_ = 0.0f;         // 低通后的归一化误差变化率
    bool  primed_x_ = false, primed_y_ = false;     // 首帧不计算微分，避免微分冲击

    // 单轴闭环计算：返回物理视线角误差（度，未经轴向符号翻转）
    float ComputeAxis(float raw_err, float fov_deg, float cur_deg, float limit_deg,
                      float dt, int sign, float& integral, float& prev_raw,
                      float& dfilt, bool& primed, float& rate_dps,
                      float& delta_deg, float& target_deg,
                      bool& saturated, bool& at_limit);
};

#endif // GIMBAL_PID_H
