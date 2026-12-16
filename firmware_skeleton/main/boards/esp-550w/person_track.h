// ============================================================================
// 文件：person_track.h
// 模块：人形追踪 —— 任务调度器（闭环总控）
// 职责：串联"抓帧 → 检测 → 卡尔曼跟踪 → 闭环 PID → 云台电机反馈"的完整闭环，
//       以独立 FreeRTOS 任务周期运行，提供 start/stop/status/调参接口。
// 依据：config.h 的人形追踪参数；StepperMotor / Ov2640Camera 真实接口。
// 依赖：person_detector.h、person_tracker.h、gimbal_pid.h、stepper_motor.h、
//       camera_ov2640.h、FreeRTOS。
// 注意：追踪与天眼推流共用摄像头，抓帧都走"复制后立即归还 fb"，互不长期占用。
//       追踪默认关闭；开启后约 6~7fps（受检测推理 113ms 限制）。
// 闭环要点：每帧从 StepperMotor::GetAngles() 读取实际角度作为反馈，
//           经 GimbalPid 计算绝对目标角，再调用 RotateToAngles() 驱动；
//           电机忙时跳过本帧下发，下一帧按最新实际角度重新收敛。
// ============================================================================
#ifndef PERSON_TRACK_H
#define PERSON_TRACK_H

#include "camera_ov2640.h"
#include "person_tracker.h"
#include <esp_err.h>
#include <atomic>
#include <cstdint>
#include <string>

// ---- 追踪状态（供 Web 后台 / MCP 读取）----
struct TrackStatus {
    bool    running;       // 追踪任务是否运行
    bool    has_target;    // 当前是否锁定目标
    int     track_id;      // 目标轨迹 ID
    float   cx, cy;        // 目标中心（归一化）
    int     missed;        // 连续丢失帧数
    float   kp, ki, kd;    // 当前 PID 参数（Kp 1/s、Ki 1/s²、Kd s）
    float   deadzone;      // 当前死区（归一化）
    float   threshold;     // 检测置信度阈值
    uint32_t frames;       // 累计处理帧数
    uint32_t fps_x100;     // 实测帧率 ×100
    // ---- 闭环遥测 ----
    float   angle_h, angle_v;     // 云台当前角度（相对追踪起点，度）
    float   target_h, target_v;   // 闭环目标角度（相对追踪起点，度）
    float   err_h, err_v;         // 视线角误差（度），正 = 目标偏右/下
    float   rate_h, rate_v;       // PID 角速度指令（度/秒）
    bool    saturated;            // 任一轴输出触发限幅/软限位
    bool    tilt_enabled;         // 垂直轴跟随是否启用
};

// ============================================================================
// PersonTrack —— 人形追踪单例总控
// ----------------------------------------------------------------------------
// 用法：
//   auto& t = PersonTrack::GetInstance();
//   t.BindCamera(camera);                  // 板级初始化后绑定摄像头
//   t.Start();                             // 开启追踪（返回 ESP_OK 成功）
//   t.Stop();                              // 停止
//   TrackStatus s = t.GetStatus();
// ============================================================================
class PersonTrack {
public:
    static PersonTrack& GetInstance();

    // 绑定摄像头（不持有所有权）。须在 Start() 前调用。
    void BindCamera(Ov2640Camera* camera) { camera_ = camera; }

    // 启动/停止追踪任务（幂等）
    esp_err_t Start();
    void Stop();
    bool IsRunning() const { return running_.load(std::memory_order_acquire); }

    // 读取状态快照
    TrackStatus GetStatus() const;

    // 运行时调参（任务每帧同步到 GimbalPid，立即生效）
    void SetPidGains(float kp, float ki, float kd, float dz);
    void SetScoreThreshold(float thr);
    void SetTiltEnabled(bool enabled) { tilt_enabled_.store(enabled, std::memory_order_release); }
    bool IsTiltEnabled() const { return tilt_enabled_.load(std::memory_order_acquire); }

private:
    PersonTrack();
    ~PersonTrack() = default;
    PersonTrack(const PersonTrack&) = delete;
    PersonTrack& operator=(const PersonTrack&) = delete;

    static void TrackTask(void* arg);   // FreeRTOS 任务入口

    Ov2640Camera* camera_ = nullptr;
    std::atomic<bool> running_{false};
    std::atomic<bool> enabled_{false};
    void* task_handle_ = nullptr;       // TaskHandle_t，用 void* 隔离 FreeRTOS 头

    // 最新状态（任务写、后台读；独立原子，读快照可能跨帧，可接受）
    std::atomic<bool>     has_target_{false};
    std::atomic<int>      track_id_{0};
    std::atomic<float>    cx_{0.5f}, cy_{0.5f};
    std::atomic<int>      missed_{0};
    std::atomic<uint32_t> frames_{0};
    std::atomic<uint32_t> fps_x100_{0};
    // 闭环遥测
    std::atomic<float>    angle_h_{0.0f}, angle_v_{0.0f};
    std::atomic<float>    target_h_{0.0f}, target_v_{0.0f};
    std::atomic<float>    err_h_{0.0f}, err_v_{0.0f};
    std::atomic<float>    rate_h_{0.0f}, rate_v_{0.0f};
    std::atomic<bool>     saturated_{false};

    // 追踪起点角度（任务启动时从电机采样，作为软限位原点；仅任务上下文读写）
    float origin_h_ = 0.0f;
    float origin_v_ = 0.0f;

    // 运行参数（后台/MCP 可并发修改，任务每帧读取）
    std::atomic<float>    kp_{0.0f}, ki_{0.0f}, kd_{0.0f};
    std::atomic<float>    deadzone_{0.0f}, threshold_{0.0f};
    std::atomic<bool>     tilt_enabled_{true};
};

#endif // PERSON_TRACK_H
