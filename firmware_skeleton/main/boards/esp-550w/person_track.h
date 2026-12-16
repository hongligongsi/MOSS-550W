// ============================================================================
// 文件：person_track.h
// 模块：人形追踪 —— 任务调度器（总控）
// 职责：串联"抓帧 → 检测 → 卡尔曼跟踪 → PID → 云台电机"的完整闭环，
//       以独立 FreeRTOS 任务周期运行，提供 start/stop/status 接口。
// 依据：config.h 的人形追踪参数；StepperMotor / Ov2640Camera 真实接口。
// 依赖：person_detector.h、person_tracker.h、gimbal_pid.h、stepper_motor.h、
//       camera_ov2640.h、FreeRTOS。
// 注意：追踪与天眼推流共用摄像头，抓帧都走"复制后立即归还 fb"，互不长期占用。
//       追踪默认关闭；开启后约 6~7fps（受检测推理 113ms 限制）。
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
    float   kp, ki, kd;    // 当前 PID 参数
    float   deadzone;      // 当前死区
    float   threshold;     // 检测置信度阈值
    uint32_t frames;       // 累计处理帧数
    uint32_t fps_x100;     // 实测帧率 ×100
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

    // 运行时调参
    void SetEnabled(bool enabled) { enabled_.store(enabled); }
    bool IsEnabled() const { return enabled_.load(std::memory_order_acquire); }
    void SetScoreThreshold(float thr);
    void SetPidGains(float kp, float ki, float kd, float dz);

private:
    PersonTrack() = default;
    ~PersonTrack() = default;
    PersonTrack(const PersonTrack&) = delete;
    PersonTrack& operator=(const PersonTrack&) = delete;

    static void TrackTask(void* arg);   // FreeRTOS 任务入口

    Ov2640Camera* camera_ = nullptr;
    std::atomic<bool> running_{false};
    std::atomic<bool> enabled_{true};   // 任务内的软开关（启停不必重建任务）
    void* task_handle_ = nullptr;       // TaskHandle_t，用 void* 隔离 FreeRTOS 头

    // 最新状态（任务写、后台读，用 atomic/简单类型，读时可能略有过时，可接受）
    std::atomic<bool>    has_target_{false};
    std::atomic<int>     track_id_{0};
    std::atomic<float>   cx_{0.5f}, cy_{0.5f};
    std::atomic<int>     missed_{0};
    std::atomic<uint32_t> frames_{0};
    std::atomic<uint32_t> fps_x100_{0};
    float kp_ = 0, ki_ = 0, kd_ = 0, deadzone_ = 0, threshold_ = 0;
};

#endif // PERSON_TRACK_H
