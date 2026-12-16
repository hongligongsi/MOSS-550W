// ============================================================================
// 文件：person_track.cc
// 模块：人形追踪 —— 任务调度器实现
// ============================================================================
#include "person_track.h"
#include "person_detector.h"
#include "gimbal_pid.h"
#include "stepper_motor.h"
#include "config.h"
#include <esp_log.h>
#include <esp_task.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <cstring>

static const char* TAG = "PersonTrack";

PersonTrack& PersonTrack::GetInstance() {
    static PersonTrack instance;
    return instance;
}

esp_err_t PersonTrack::Start() {
    if (running_.load(std::memory_order_acquire)) return ESP_OK;
    if (camera_ == nullptr) {
        ESP_LOGE(TAG, "Camera not bound; call BindCamera() first");
        return ESP_ERR_INVALID_STATE;
    }

    // 懒加载检测器（首帧模型加载）
    if (!PersonDetector::GetInstance().Initialize()) {
        ESP_LOGE(TAG, "PersonDetector init failed");
        return ESP_FAIL;
    }

    enabled_.store(true);
    running_.store(true);
    xTaskCreate(TrackTask, "person_track", 8192, this, 5,
                reinterpret_cast<TaskHandle_t*>(&task_handle_));
    ESP_LOGI(TAG, "Tracking task started (interval=%dms)", TRACK_INTERVAL_MS);
    return ESP_OK;
}

void PersonTrack::Stop() {
    if (!running_.exchange(false)) return;
    enabled_.store(false);
    // 任务在下一个循环检测到 running_=false 后自行退出并置空句柄；
    // 不在这里 vTaskDelete，避免在任务自身上下文外删除导致竞态。
    ESP_LOGI(TAG, "Tracking task stop requested");
}

void PersonTrack::SetScoreThreshold(float thr) {
    PersonDetector::GetInstance().SetScoreThreshold(thr);
    threshold_ = PersonDetector::GetInstance().GetScoreThreshold();
}

void PersonTrack::SetPidGains(float kp, float ki, float kd, float dz) {
    // 通过共享配置传递给任务里的 PID 实例；任务每帧读取这些成员。
    kp_ = kp; ki_ = ki; kd_ = kd; deadzone_ = dz;
}

TrackStatus PersonTrack::GetStatus() const {
    TrackStatus s;
    s.running   = running_.load(std::memory_order_acquire);
    s.has_target= has_target_.load(std::memory_order_acquire);
    s.track_id  = track_id_.load(std::memory_order_acquire);
    s.cx        = cx_.load(std::memory_order_acquire);
    s.cy        = cy_.load(std::memory_order_acquire);
    s.missed    = missed_.load(std::memory_order_acquire);
    s.frames    = frames_.load(std::memory_order_acquire);
    s.fps_x100  = fps_x100_.load(std::memory_order_acquire);
    s.kp = kp_; s.ki = ki_; s.kd = kd_;
    s.deadzone = deadzone_;
    s.threshold = threshold_;
    return s;
}

void PersonTrack::TrackTask(void* arg) {
    auto* self = static_cast<PersonTrack*>(arg);
    auto& detector = PersonDetector::GetInstance();
    PersonTracker tracker;
    GimbalPid pid;

    // 运行参数：若后台设过则用后台值，否则用 config.h 默认
    if (self->kp_ != 0 || self->ki_ != 0 || self->kd_ != 0) {
        pid.SetGains(self->kp_, self->ki_, self->kd_);
    }
    if (self->deadzone_ != 0) pid.SetDeadzone(self->deadzone_);

    TickType_t last_wake = xTaskGetTickCount();
    uint32_t fps_frames = 0;
    TickType_t fps_tick = last_wake;

    while (self->running_.load(std::memory_order_acquire)) {
        if (!self->enabled_.load(std::memory_order_acquire)) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        // ---- 1) 抓一帧 JPEG（复制后立即归还 fb，与天眼推流兼容）----
        std::string jpeg;
        if (self->camera_ != nullptr && self->camera_->GetJpegFrame(jpeg)) {
            // ---- 2) 行人检测 ----
            std::vector<PersonBox> boxes;
            int n = detector.Detect(
                reinterpret_cast<const uint8_t*>(jpeg.data()), jpeg.size(), boxes);

            if (n >= 0) {
                // ---- 3) 卡尔曼跟踪 ----
                TrackResult target = tracker.Update(boxes);

                // 更新共享状态
                self->has_target_.store(target.valid);
                self->track_id_.store(target.track_id);
                self->cx_.store(target.cx);
                self->cy_.store(target.cy);
                self->missed_.store(target.missed);

                // ---- 4) PID 计算 → 驱动电机 ----
                PidOutput out = pid.Compute(target);
                if (out.move) {
                    auto& motor = StepperMotor::GetInstance();
                    // 只驱动水平轴（云台主追踪轴）；垂直轴可按需启用。
                    // 用相对角度：把 PID 输出的角度增量作为目标位置。
                    // 注意：RotateAxis 期望整数度，这里取整并限幅。
                    int deg = (int)(out.h_deg + (out.h_deg >= 0 ? 0.5f : -0.5f));
                    if (deg != 0 && !motor.IsBusy()) {
                        int dir = deg > 0 ? StepperMotor::DIR_POS : StepperMotor::DIR_NEG;
                        motor.RotateAxis(StepperMotor::Axis::Horizontal,
                                         deg < 0 ? -deg : deg, dir);
                    }
                }
                self->frames_.fetch_add(1);
                fps_frames++;
            }
        }

        // ---- 5) 帧率统计（每秒更新一次）----
        TickType_t now = xTaskGetTickCount();
        if (now - fps_tick >= pdMS_TO_TICKS(1000)) {
            float sec = (now - fps_tick) / (float)configTICK_RATE_HZ;
            self->fps_x100_.store(sec > 0 ? (uint32_t)(fps_frames / sec * 100) : 0);
            fps_frames = 0;
            fps_tick = now;
        }

        // ---- 6) 按周期休眠（绝对时刻，避免累积漂移）----
        // vTaskDelayUntil 内部会推进 last_wake，不要手动再累加。
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(TRACK_INTERVAL_MS));
    }

    ESP_LOGI(TAG, "Tracking task exited");
    self->task_handle_ = nullptr;
    vTaskDelete(nullptr);
}
