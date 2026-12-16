// ============================================================================
// 文件：person_track.cc
// 模块：人形追踪 —— 任务调度器（闭环总控）实现
// ============================================================================
#include "person_track.h"
#include "person_detector.h"
#include "gimbal_pid.h"
#include "stepper_motor.h"
#include "config.h"
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <cstring>

static const char* TAG = "PersonTrack";

PersonTrack::PersonTrack() {
    // 构造函数初始化运行参数为 config.h 默认值（后台/MCP 可再覆盖）
    kp_.store(TRACK_PID_KP);
    ki_.store(TRACK_PID_KI);
    kd_.store(TRACK_PID_KD);
    deadzone_.store(TRACK_PID_DEADZONE);
    threshold_.store(TRACK_SCORE_THRESHOLD);
    tilt_enabled_.store(TRACK_TILT_ENABLED);
}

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
    // 把后台设定的阈值同步给检测器，避免重启任务后回落到默认值
    PersonDetector::GetInstance().SetScoreThreshold(threshold_.load());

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
    if (thr < 0.05f) thr = 0.05f;
    if (thr > 0.95f) thr = 0.95f;
    threshold_.store(thr);
    PersonDetector::GetInstance().SetScoreThreshold(thr);
}

void PersonTrack::SetPidGains(float kp, float ki, float kd, float dz) {
    // 写原子变量即可；追踪任务每帧读取并同步到 GimbalPid（GimbalPid 内部再钳位）
    kp_.store(kp);
    ki_.store(ki);
    kd_.store(kd);
    deadzone_.store(dz);
}

TrackStatus PersonTrack::GetStatus() const {
    TrackStatus s;
    s.running    = running_.load(std::memory_order_acquire);
    s.has_target = has_target_.load(std::memory_order_acquire);
    s.track_id   = track_id_.load(std::memory_order_acquire);
    s.cx         = cx_.load(std::memory_order_acquire);
    s.cy         = cy_.load(std::memory_order_acquire);
    s.missed     = missed_.load(std::memory_order_acquire);
    s.frames     = frames_.load(std::memory_order_acquire);
    s.fps_x100   = fps_x100_.load(std::memory_order_acquire);
    s.kp = kp_.load(std::memory_order_acquire);
    s.ki = ki_.load(std::memory_order_acquire);
    s.kd = kd_.load(std::memory_order_acquire);
    s.deadzone = deadzone_.load(std::memory_order_acquire);
    s.threshold = threshold_.load(std::memory_order_acquire);
    // 闭环遥测
    s.angle_h  = angle_h_.load(std::memory_order_acquire);
    s.angle_v  = angle_v_.load(std::memory_order_acquire);
    s.target_h = target_h_.load(std::memory_order_acquire);
    s.target_v = target_v_.load(std::memory_order_acquire);
    s.err_h    = err_h_.load(std::memory_order_acquire);
    s.err_v    = err_v_.load(std::memory_order_acquire);
    s.rate_h   = rate_h_.load(std::memory_order_acquire);
    s.rate_v   = rate_v_.load(std::memory_order_acquire);
    s.saturated = saturated_.load(std::memory_order_acquire);
    s.tilt_enabled = tilt_enabled_.load(std::memory_order_acquire);
    return s;
}

void PersonTrack::TrackTask(void* arg) {
    auto* self = static_cast<PersonTrack*>(arg);
    auto& detector = PersonDetector::GetInstance();
    auto& motor = StepperMotor::GetInstance();
    PersonTracker tracker;
    GimbalPid pid;
    pid.SetAxisSign(TRACK_PAN_SIGN, TRACK_TILT_SIGN);

    // 以启动瞬间的云台角度为"追踪起点"：软限位、遥测角度都相对该原点
    motor.GetAngles(self->origin_h_, self->origin_v_);
    self->angle_h_.store(0.0f, std::memory_order_release);
    self->angle_v_.store(0.0f, std::memory_order_release);
    self->target_h_.store(0.0f, std::memory_order_release);
    self->target_v_.store(0.0f, std::memory_order_release);

    TickType_t last_wake = xTaskGetTickCount();
    uint32_t fps_frames = 0;
    TickType_t fps_tick = last_wake;
    int64_t last_ctrl_us = esp_timer_get_time();   // 上一控制帧时刻，用于计算 dt

    while (self->running_.load(std::memory_order_acquire)) {
        if (!self->enabled_.load(std::memory_order_acquire)) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        // ---- 0) 每帧同步后台/MCP 下发的 PID 参数（运行时生效）----
        const bool tilt_on = self->tilt_enabled_.load(std::memory_order_acquire);
        pid.SetGains(self->kp_.load(std::memory_order_acquire),
                     self->ki_.load(std::memory_order_acquire),
                     self->kd_.load(std::memory_order_acquire));
        pid.SetDeadzone(self->deadzone_.load(std::memory_order_acquire));

        // ---- 1) 抓一帧 JPEG（复制后立即归还 fb，与天眼推流兼容）----
        std::string jpeg;
        if (self->camera_ != nullptr && self->camera_->GetJpegFrame(jpeg)) {
            // ---- 2) 行人检测 ----
            std::vector<PersonBox> boxes;
            int n = detector.Detect(
                reinterpret_cast<const uint8_t*>(jpeg.data()), jpeg.size(), boxes);

            if (n >= 0) {
                // ---- 3) 卡尔曼跟踪 ----
                const TrackResult target = tracker.Update(boxes);

                // ---- 4) 读取电机实际角度（闭环反馈）----
                float h_abs = 0.0f, v_abs = 0.0f;
                motor.GetAngles(h_abs, v_abs);
                PidInput in;
                in.cur_h_deg = h_abs - self->origin_h_;
                in.cur_v_deg = v_abs - self->origin_v_;
                const int64_t now_us = esp_timer_get_time();
                in.dt = static_cast<float>(now_us - last_ctrl_us) / 1000000.0f;
                last_ctrl_us = now_us;
                in.tilt_enabled = tilt_on;

                // ---- 5) 闭环 PID：视线角误差 → 角速度 → 绝对目标角 ----
                const PidOutput out = pid.Compute(target, in);

                // 更新共享状态（Web / MCP 读取）
                self->has_target_.store(target.valid);
                self->track_id_.store(target.track_id);
                self->cx_.store(target.cx);
                self->cy_.store(target.cy);
                self->missed_.store(target.missed);
                self->angle_h_.store(in.cur_h_deg);
                self->angle_v_.store(in.cur_v_deg);
                self->target_h_.store(out.h_target_deg);
                self->target_v_.store(out.v_target_deg);
                self->err_h_.store(out.err_h_deg);
                self->err_v_.store(out.err_v_deg);
                self->rate_h_.store(out.h_rate_dps);
                self->rate_v_.store(out.v_rate_dps);
                self->saturated_.store(out.saturated_h || out.saturated_v);

                // ---- 6) 驱动电机：电机空闲才下发，忙则等下一帧按新反馈重算 ----
                if (out.move && !motor.IsBusy()) {
                    motor.RotateToAngles(self->origin_h_ + out.h_target_deg,
                                         self->origin_v_ + out.v_target_deg);
                }
                self->frames_.fetch_add(1);
                fps_frames++;
            }
        }

        // ---- 7) 帧率统计（每秒更新一次）----
        TickType_t now = xTaskGetTickCount();
        if (now - fps_tick >= pdMS_TO_TICKS(1000)) {
            float sec = (now - fps_tick) / (float)configTICK_RATE_HZ;
            self->fps_x100_.store(sec > 0 ? (uint32_t)(fps_frames / sec * 100) : 0);
            fps_frames = 0;
            fps_tick = now;
        }

        // ---- 8) 按周期休眠（绝对时刻，避免累积漂移）----
        // vTaskDelayUntil 内部会推进 last_wake，不要手动再累加。
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(TRACK_INTERVAL_MS));
    }

    ESP_LOGI(TAG, "Tracking task exited");
    self->task_handle_ = nullptr;
    vTaskDelete(nullptr);
}
