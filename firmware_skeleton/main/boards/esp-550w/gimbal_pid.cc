// ============================================================================
// 文件：gimbal_pid.cc
// 模块：人形追踪 —— PID 云台闭环控制实现
// 说明：所有阈值/增益来自 config.h；本文件不直接访问硬件，输入由调用方
//       （PersonTrack）从 StepperMotor::GetAngles() 采样后传入，便于主机单测。
// ============================================================================
#include "gimbal_pid.h"
#include "config.h"
#include <cmath>

namespace {
// 帧周期钳位：过小会让微分项爆炸，过大让积分步长过粗
constexpr float kMinDt = 0.02f;
constexpr float kMaxDt = 0.50f;

inline float Clamp(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}
}  // namespace

GimbalPid::GimbalPid()
    : kp_(TRACK_PID_KP),
      ki_(TRACK_PID_KI),
      kd_(TRACK_PID_KD),
      deadzone_(TRACK_PID_DEADZONE),
      h_sign_(TRACK_PAN_SIGN >= 0 ? 1 : -1),
      v_sign_(TRACK_TILT_SIGN >= 0 ? 1 : -1),
      rate_max_(TRACK_PID_RATE_MAX),
      out_max_(TRACK_PID_OUT_MAX),
      min_step_(TRACK_PID_MIN_STEP_DEG),
      pan_limit_(TRACK_PAN_LIMIT_DEG),
      tilt_limit_(TRACK_TILT_LIMIT_DEG) {}

void GimbalPid::Reset() {
    integral_x_ = integral_y_ = 0.0f;
    prev_raw_x_ = prev_raw_y_ = 0.0f;
    dfilt_x_ = dfilt_y_ = 0.0f;
    primed_x_ = primed_y_ = false;
}

void GimbalPid::SetGains(float kp, float ki, float kd) {
    // 负增益无物理意义，统一钳到 0；上限做保护，避免后台误输入导致疯转
    kp_ = Clamp(kp, 0.0f, 20.0f);
    ki_ = Clamp(ki, 0.0f, 5.0f);
    kd_ = Clamp(kd, 0.0f, 5.0f);
}

void GimbalPid::SetDeadzone(float dz) {
    deadzone_ = Clamp(dz, 0.0f, 0.3f);
}

void GimbalPid::SetLimits(float rate_max_dps, float out_max_deg, float min_step_deg,
                          float pan_limit_deg, float tilt_limit_deg) {
    rate_max_ = Clamp(rate_max_dps, 5.0f, 180.0f);
    out_max_ = Clamp(out_max_deg, 0.1f, 30.0f);
    min_step_ = Clamp(min_step_deg, 0.05f, 2.0f);
    pan_limit_ = Clamp(pan_limit_deg, 10.0f, 180.0f);
    tilt_limit_ = Clamp(tilt_limit_deg, 10.0f, 90.0f);
}

// ============================================================================
// 单轴闭环：视线角误差 → 角速度指令 → 角度增量 → 绝对目标角
// ----------------------------------------------------------------------------
// 参数：
//   raw_err  归一化误差 (target.c - 0.5)，范围 [-0.5, 0.5]
//   fov_deg  该轴视场角（度）
//   cur_deg  该轴当前实际角度（度，相对原点）
//   limit_deg 相对原点的软限位（±度）
//   dt       帧周期（秒）
//   sign     轴向符号：+1 表示电机正转使目标回到中心；-1 相反
// 返回：物理视线角误差（度），正 = 目标偏右/偏下
// ============================================================================
float GimbalPid::ComputeAxis(float raw_err, float fov_deg, float cur_deg, float limit_deg,
                             float dt, int sign, float& integral, float& prev_raw,
                             float& dfilt, bool& primed, float& rate_dps,
                             float& delta_deg, float& target_deg,
                             bool& saturated, bool& at_limit) {
    rate_dps = 0.0f;
    delta_deg = 0.0f;
    target_deg = cur_deg;
    saturated = false;
    at_limit = false;

    const float err_deg = raw_err * fov_deg;   // 物理视线角误差（度）

    // ---- 死区：画面中心附近不动作；积分与微分状态缓慢泄放，避免退出死区时突变 ----
    if (std::fabs(raw_err) < deadzone_) {
        integral *= 0.85f;
        dfilt *= 0.70f;
        prev_raw = raw_err;
        if (!primed) primed = true;            // 死区内也算完成微分基准初始化
        return err_deg;
    }

    // ---- 控制误差（乘轴向符号）：正 → 电机需向正方向转 ----
    const float e = err_deg * static_cast<float>(sign);

    // ---- 积分项：条件积分，仅在输出未饱和时累加（抗 windup）----
    float integral_next = Clamp(integral + e * dt, -TRACK_PID_I_MAX, TRACK_PID_I_MAX);

    // ---- 微分项：对归一化误差做差分，一阶低通后乘 FOV 转成度/秒尺度 ----
    float d_term = 0.0f;
    if (primed) {
        const float d_raw = (raw_err - prev_raw) / dt;         // 归一化/秒
        const float alpha = dt / (TRACK_PID_D_FILTER_TAU + dt);
        dfilt += alpha * (d_raw - dfilt);
        d_term = kd_ * dfilt * fov_deg * static_cast<float>(sign);  // 度/秒
    } else {
        // 复位后的第一帧：只建立基准，不产生微分冲击
        primed = true;
        dfilt = 0.0f;
    }
    prev_raw = raw_err;

    // ---- 速度式 PID 输出（度/秒）----
    float rate = kp_ * e + ki_ * integral_next + d_term;
    const float rate_unclamped = rate;
    rate = Clamp(rate, -rate_max_, rate_max_);
    saturated = (rate != rate_unclamped);

    // 条件积分：饱和且误差仍在向饱和方向推时冻结积分；反向误差允许退出饱和
    const bool pushing_saturation = saturated && ((rate > 0.0f && e > 0.0f) ||
                                                  (rate < 0.0f && e < 0.0f));
    if (!pushing_saturation) integral = integral_next;

    // ---- 单帧角度增量（限幅）----
    float delta = Clamp(rate * dt, -out_max_, out_max_);

    // ---- 闭环位置：以实际反馈角为起点，叠加增量并做软限位 ----
    float target = cur_deg + delta;
    if (limit_deg > 0.0f) {
        const float clamped = Clamp(target, -limit_deg, limit_deg);
        // 顶到限位且仍在向外推：标记 at_limit，输出置零避免持续打步进
        if (clamped != target) {
            at_limit = true;
            target = clamped;
            saturated = true;
        }
    }
    delta = target - cur_deg;

    // ---- 小于最小步进阈值不动作，防止步进电机细碎抖动 ----
    if (std::fabs(delta) < min_step_) {
        delta = 0.0f;
        target = cur_deg;
        rate_dps = 0.0f;
        return err_deg;
    }

    // 反算实际下发速度，供后台展示（与目标增量一致）
    rate_dps = delta / dt;
    delta_deg = delta;
    target_deg = target;
    return err_deg;
}

PidOutput GimbalPid::Compute(const TrackResult& target, const PidInput& in) {
    PidOutput out;
    const float dt = Clamp(in.dt, kMinDt, kMaxDt);
    out.h_target_deg = in.cur_h_deg;
    out.v_target_deg = in.cur_v_deg;

    // 目标丢失：复位控制器，目标角保持在当前实际角（云台停在原地，不乱转）
    if (!target.valid) {
        Reset();
        return out;
    }

    const float raw_x = target.cx - 0.5f;
    const float raw_y = target.cy - 0.5f;

    // 水平轴：始终启用闭环
    out.err_h_deg = ComputeAxis(raw_x, TRACK_CAM_FOV_H_DEG, in.cur_h_deg,
                                pan_limit_, dt, h_sign_,
                                integral_x_, prev_raw_x_, dfilt_x_, primed_x_,
                                out.h_rate_dps, out.h_delta_deg, out.h_target_deg,
                                out.saturated_h, out.at_limit_h);

    // 垂直轴：可选。关闭时只汇报误差并泄放内部状态，目标保持当前角
    if (in.tilt_enabled) {
        out.err_v_deg = ComputeAxis(raw_y, TRACK_CAM_FOV_V_DEG, in.cur_v_deg,
                                    tilt_limit_, dt, v_sign_,
                                    integral_y_, prev_raw_y_, dfilt_y_, primed_y_,
                                    out.v_rate_dps, out.v_delta_deg, out.v_target_deg,
                                    out.saturated_v, out.at_limit_v);
    } else {
        out.err_v_deg = raw_y * TRACK_CAM_FOV_V_DEG;
        integral_y_ *= 0.8f;
        dfilt_y_ *= 0.8f;
        prev_raw_y_ = raw_y;
        primed_y_ = true;
    }

    out.move = (std::fabs(out.h_delta_deg) >= min_step_) ||
               (std::fabs(out.v_delta_deg) >= min_step_);
    return out;
}
