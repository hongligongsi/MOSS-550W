// ============================================================================
// 文件：stepper_motor.cc
// 模块：74HC595 双轴步进电机驱动实现
// 职责：通过 3 根 GPIO 串行驱动 74HC595 扩展出 8 相信号，控制两颗 24BYJ48；
//       实现旋转、停止、转速、角度记忆（NVS）、复位/唤醒基准点保存。
// 依据：反编译 FUN_4201d838 / FUN_4201d958 / FUN_4201d8a0(锁存) /
//       FUN_4201dbe8(stopMotor) / FUN_4201b2e9(rotateAngle)；
//       日志 "HC595 singleton created (gpio=%d,%d,%d)"、
//       "NVS数据不存在，初始化当前角度为0"、"Failed to save new motor state"。
// 依赖：config.h、nvs_flash.h/nvs.h、esp_timer.h、driver/gpio.h。
// 注意：旋转已改为 esp_timer 异步驱动（每拍约 200~1500us 可调），
//       MCP/Web 后台调用 RotateAxis 立即返回"已启动"，实际旋转在后台执行；
//       长时间旋转不再阻塞 MCP 回调线程（原骨架 vTaskDelay 同步循环已移除）。
// ============================================================================
#include "stepper_motor.h"
#include "motor_logic.h"
#include "mcp_logic.h"
#include <esp_log.h>
#include <esp_timer.h>
#include <nvs_flash.h>
#include <nvs.h>
#include <cJSON.h>

#include <cmath>
#include <cstdio>
#include <cstring>

#define TAG "StepperMotor"

// 四相八拍相序（头文件声明，这里给出 constexpr 定义）
constexpr uint8_t StepperMotor::PHASE_SEQUENCE[8];

// 单例（对应反编译 DAT_420022c4）
static StepperMotor* g_stepper_instance = nullptr;

// ---------------------------------------------------------------------------
// Per-axis 运行时上下文（esp_timer 回调里访问）
// 头文件里没有暴露这些字段 —— 这里在 .cc 内用匿名 struct 隔离。
// 每个轴一个（[0]=水平 [1]=垂直）。
// ---------------------------------------------------------------------------
namespace {
struct StepCtx {
    int remaining_steps = 0;        // 剩余要发的拍数
    int done_steps = 0;             // 已发出的拍数（平滑启停曲线用）
    int phase_idx = 0;              // 当前在 8 拍相序表中的索引
    int direction = 1;              // 正或负（决定相序表正读还是反读）
    int total_steps = 0;            // 本次旋转总步数（用于日志）
    uint32_t base_interval_us = 0;  // 匀速段基准拍间隔
    int ramp_steps = 0;             // 加减速段拍数
    uint8_t phase_nibble = 0;       // 本轴当前输出到 HC595 的 4 位相序（未运行为 0）
    bool save_on_done = true;       // 完成时是否落盘 NVS
} g_step_ctx[2];

// 按两轴当前相序合成 HC595 的 8 位输出：水平占低 4 位，垂直占高 4 位。
// 之前每轴直接写 8 位会把另一轴清零导致双轴同时转动互相打断，这里统一合成。
inline uint8_t ComposePhaseOutput() {
    return static_cast<uint8_t>((g_step_ctx[0].phase_nibble & 0x0F) |
                                ((g_step_ctx[1].phase_nibble & 0x0F) << 4));
}
}  // namespace

// ============================================================================
// 构造函数 —— 对应反编译 FUN_4201d838 + FUN_4201d958
// ============================================================================
StepperMotor::StepperMotor(gpio_num_t ds, gpio_num_t shcp, gpio_num_t stcp)
    : pin_ds_(ds), pin_shcp_(shcp), pin_stcp_(stcp) {
    // 配置 3 根 GPIO 为输出（HC595: DS / SHCP / STCP）
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << pin_ds_) | (1ULL << pin_shcp_) | (1ULL << pin_stcp_),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io_conf));

    // 反编译日志："HC595 singleton created (gpio=%d,%d,%d)"
    ESP_LOGI(TAG, "HC595 singleton created (gpio=%d,%d,%d)", ds, shcp, stcp);

    // 创建 esp_timer（但不启动）。periodic 类型，后续由 RotateAxis 按需 start。
    // 两个轴各一个；name 加 "H"/"V" 方便 xtensa-time-dbg 查看。
    esp_timer_create_args_t tcfg_h = {
        .callback = OnStepTimer,
        .arg = reinterpret_cast<void*>(0),  // axis = 0 (Horizontal)
        .dispatch_method = ESP_TIMER_TASK,   // 让定时器在专用任务上下文回调，避免回调里做太多事阻塞硬中断
        .name = "step_H",
        .skip_unhandled_events = true,
    };
    esp_timer_create(&tcfg_h, &step_timer_[0]);

    esp_timer_create_args_t tcfg_v = {
        .callback = OnStepTimer,
        .arg = reinterpret_cast<void*>(1),  // axis = 1 (Vertical)
        .dispatch_method = ESP_TIMER_TASK,
        .name = "step_V",
        .skip_unhandled_events = true,
    };
    esp_timer_create(&tcfg_v, &step_timer_[1]);

    LoadFromNvs();
}

StepperMotor& StepperMotor::GetInstance() {
    if (g_stepper_instance == nullptr) {
        g_stepper_instance = new StepperMotor();
    }
    return *g_stepper_instance;
}

// ============================================================================
// HC595 串行移位 —— 8 位数据，MSB 先出
// 时序：SHCP 拉低 → DS 置位 → SHCP 拉高（上升沿把 DS 移入移位寄存器），
//       循环 8 次后 STCP 产生一个上升沿，把 8 位并行锁存到输出引脚。
// 为什么 MSB 先出：PHASE_SEQUENCE 的相位字节按 Q7..Q0 排列，先送高位
//       才能让第一个到达的位最终落在 Q7（两颗电机各占 4 相，共 8 相）。
// 对应反编译 stopMotor 里的 gpio_set_level 循环 + FUN_4201d8a0 锁存。
// ============================================================================
void StepperMotor::ShiftOut(uint8_t data) {
    for (int i = 7; i >= 0; --i) {
        gpio_set_level(pin_shcp_, 0);
        gpio_set_level(pin_ds_, (data >> i) & 0x01);
        gpio_set_level(pin_shcp_, 1);   // 上升沿移位
    }
    gpio_set_level(pin_stcp_, 0);
    gpio_set_level(pin_stcp_, 1);       // 上升沿锁存到输出寄存器
}

// ============================================================================
// esp_timer 回调：每拍发一次 ShiftOut，步数到 0 时停止
// ---------------------------------------------------------------------------
// dispatch_method = ESP_TIMER_TASK → 运行在定时器专属任务（非硬中断），
// 里面可以安全调用 ShiftOut（GPIO 操作，< 100ns）、打印日志等。
// 每拍：发相序 → 更新拍索引 → 减剩余步数 → 到 0 停 timer + 更新角度 + NVS
// ============================================================================
void StepperMotor::OnStepTimer(void* arg) {
    int axis = reinterpret_cast<uintptr_t>(arg);
    auto& ctx = g_step_ctx[axis];
    auto& self = GetInstance();

    if (!self.running_[axis] || ctx.remaining_steps <= 0) {
        // 保持窗口到期（或 StopMotor 在 timer 触发间隙里清了标志）：
        // 释放本轴相序；两轴都空闲且都不再保持时整机断电。
        if (self.hold_active_[axis]) {
            self.hold_active_[axis] = false;
            ctx.phase_nibble = 0;
            if (!self.running_[0] && !self.running_[1] &&
                !self.hold_active_[0] && !self.hold_active_[1]) {
                self.ShiftOut(0x00);
                self.coils_energized_ = false;
            } else {
                self.ShiftOut(ComposePhaseOutput());
            }
        }
        if (self.step_timer_[axis]) esp_timer_stop(self.step_timer_[axis]);
        return;
    }

    // 1. 发一拍（按方向决定相序表正向还是反向）；两轴输出合成后一次锁存
    uint8_t phase = self.PHASE_SEQUENCE[
        ctx.direction > 0 ? (ctx.phase_idx % 8)
                         : ((8 - (ctx.phase_idx % 8)) % 8)];
    ctx.phase_nibble = (axis == 0) ? (phase & 0x0F) : (phase & 0x0F);
    self.ShiftOut(ComposePhaseOutput());
    self.coils_energized_ = true;

    // 2. 更新拍索引 + 已发/剩余步数
    ctx.phase_idx++;
    ctx.done_steps++;
    ctx.remaining_steps--;

    if (ctx.remaining_steps <= 0) {
        // 3. 完成：停止 timer，更新角度，落盘
        if (self.step_timer_[axis]) esp_timer_stop(self.step_timer_[axis]);
        self.running_[axis] = false;

        // 角度换算：steps / 4096 * 360 度（24BYJ48 每圈 4096 拍）
        float delta = motor_logic::StepsToDegreesFloat(
            static_cast<float>(ctx.total_steps)) * static_cast<float>(ctx.direction);
        self.current_angle_[axis] += delta;

        if (ctx.save_on_done) self.SaveToNvs();
        ESP_LOGI(TAG, "Motor axis %d done: angle=%.2f", axis, self.current_angle_[axis]);

        // 4. 空档期保持力矩：保留本轴最后相序带电 kHoldAfterStopUs，
        //    防止云台在换向/停稳间隙受重力溜位；到期由定时器回调自动释相断电。
        self.hold_active_[axis] = true;
        self.ShiftOut(ComposePhaseOutput());
        self.coils_energized_ = true;
        if (self.step_timer_[axis] != nullptr) {
            esp_timer_start_once(self.step_timer_[axis], kHoldAfterStopUs);
        }
        return;
    }

    // 未完成：按平滑启停曲线安排下一拍（one-shot 定时器重武装）
    const uint32_t next_us = motor_logic::RampStepIntervalUs(
        ctx.base_interval_us, ctx.done_steps, ctx.total_steps, ctx.ramp_steps);
    if (self.step_timer_[axis] != nullptr) {
        esp_timer_start_once(self.step_timer_[axis], next_us);
    }
}

// ============================================================================
// 停止电机 —— 对应反编译 FUN_4201dbe8
// 反编译伪代码：清运行标志 → esp_timer_stop → 4 相逐相清零 → 锁存 → NVS 保存
// ============================================================================
void StepperMotor::StopMotor(Axis axis) {
    int idx = (axis == Axis::Vertical) ? 1 : 0;
    int count = (axis == Axis::Both) ? 2 : 1;

    for (int i = 0; i < count; ++i) {
        int a = (axis == Axis::Both) ? i : idx;
        running_[a] = false;
        if (step_timer_[a] != nullptr) {
            esp_timer_stop(step_timer_[a]);
        }
        // 重置上下文与浮点残留（中途急停不补转，清掉零头避免下次漂移）
        g_step_ctx[a].remaining_steps = 0;
        g_step_ctx[a].done_steps = 0;
        g_step_ctx[a].phase_idx = 0;
        g_step_ctx[a].phase_nibble = 0;
        step_residual_[a] = 0.0f;
        hold_active_[a] = false;
    }

    // 仅清零被停止轴的相序，另一轴若在运行则保持其输出
    if (axis == Axis::Both || (!running_[0] && !running_[1])) {
        ShiftOut(0x00);
        coils_energized_ = false;
    } else {
        ShiftOut(ComposePhaseOutput());
    }
    ESP_LOGI(TAG, "Motor stopped, 当前角度 H=%.2f V=%.2f",
             current_angle_[0], current_angle_[1]);

    SaveToNvs();
}

// ============================================================================
// 启动单轴步进定时器（内部辅助）
// ---------------------------------------------------------------------------
// 返回 true 表示成功启动；失败时回滚本轴状态，避免 running_ 残留。
// ============================================================================
bool StepperMotor::StartAxisSteps(int axis_idx, int steps, int direction, uint32_t interval_us) {
    if (steps <= 0) return true;
    if (axis_idx < 0 || axis_idx > 1) return false;

    auto& ctx = g_step_ctx[axis_idx];
    ctx.remaining_steps = steps;
    ctx.total_steps = steps;
    ctx.done_steps = 0;
    ctx.direction = direction < 0 ? -1 : 1;
    ctx.phase_idx = 0;
    ctx.phase_nibble = 0;
    ctx.base_interval_us = interval_us;
    ctx.ramp_steps = motor_logic::RampStepsForTotal(steps);
    ctx.save_on_done = true;

    hold_active_[axis_idx] = false;   // 重新启动即取消上一轮保持窗口
    running_[axis_idx] = true;
    ESP_LOGI(TAG, "Start step motor: axis=%d steps=%d dir=%d interval=%uus rpm=%u ramp=%d",
             axis_idx, steps, ctx.direction, interval_us, rpm_, ctx.ramp_steps);

    if (step_timer_[axis_idx] == nullptr) {
        running_[axis_idx] = false;
        ctx.remaining_steps = 0;
        return false;
    }
    // 平滑启动：第一拍间隔按缓启曲线拉长，之后在回调里逐拍重武装 one-shot
    const uint32_t first_us = motor_logic::RampStepIntervalUs(
        interval_us, 0, steps, ctx.ramp_steps);
    esp_err_t rc = esp_timer_start_once(step_timer_[axis_idx], first_us);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "esp_timer_start_once failed: 0x%x, axis=%d", rc, axis_idx);
        running_[axis_idx] = false;
        ctx.remaining_steps = 0;
        return false;
    }
    return true;
}

// ============================================================================
// 旋转指定角度 —— 对应反编译 FUN_4201b2e9 rotateAngle
// ---------------------------------------------------------------------------
// 异步版本：启动 esp_timer，立即返回 true；实际旋转在后台执行。
// 并发策略：水平与垂直轴各自有独立定时器，互斥粒度从"全局"细化到"轴"：
//   只旋转水平轴时，垂直轴仍可独立执行；Both 要求两轴都空闲。
//   这样 Web 与 MCP 可以同时控制不同轴，也修复了原 rotate_both 先起水平轴
//   又被全局 IsBusy 拒绝垂直轴的缺陷。
// ============================================================================
bool StepperMotor::RotateAxis(Axis axis, int angle, int direction) {
    if (!mcp_logic::IsValidAngle(angle)) {
        ESP_LOGE(TAG, "角度无效：必须为 1-360");
        return false;
    }
    if (IsAxisBusy(axis)) {
        ESP_LOGW(TAG, "目标轴正忙，请稍后再试");
        return false;
    }
    if (rpm_ < 1 || rpm_ > 15) {
        ESP_LOGE(TAG, "转速无效：必须为 0-15RPM");
        return false;
    }

    const uint32_t interval_us = motor_logic::StepIntervalUs(rpm_);
    const int dir = mcp_logic::NormalizeDirection(direction);

    // 计算指定轴本次实际需要走的拍数（垂直轴相对复位基准点做 ±90° 软限位）
    auto steps_for = [&](int axis_idx, int& out_dir) -> int {
        float target = current_angle_[axis_idx] +
                       static_cast<float>(dir) * static_cast<float>(angle);
        if (axis_idx == 1) {
            const float clamped = motor_logic::ClampAxisTarget(1, target, reset_base_[1]);
            if (clamped != target) {
                ESP_LOGW(TAG, "垂直轴触发 ±90° 软限位：目标 %.1f° 限制为 %.1f°",
                         target, clamped);
                target = clamped;
            }
        }
        const float delta = target - current_angle_[axis_idx];
        if (std::fabs(delta) < align_threshold_deg_) return 0;
        out_dir = delta >= 0.0f ? 1 : -1;
        return static_cast<int>(std::lround(
            motor_logic::DegreesToStepsFloat(std::fabs(delta))));
    };

    int started_axes = 0;
    if (axis == Axis::Both) {
        int hd = dir, vd = dir;
        const int h_steps = steps_for(0, hd);
        const int v_steps = steps_for(1, vd);
        if (h_steps <= 0 && v_steps <= 0) {
            ESP_LOGI(TAG, "双轴均已在限位/对准范围内，无需转动");
            return false;
        }
        if ((h_steps > 0 && !StartAxisSteps(0, h_steps, hd, interval_us)) ||
            (v_steps > 0 && !StartAxisSteps(1, v_steps, vd, interval_us))) {
            StopMotor(Axis::Both);
            return false;
        }
        started_axes = (h_steps > 0 ? 1 : 0) + (v_steps > 0 ? 1 : 0);
    } else {
        const int idx = (axis == Axis::Vertical) ? 1 : 0;
        int d = dir;
        const int steps = steps_for(idx, d);
        if (steps <= 0) {
            ESP_LOGW(TAG, "轴 %d 已在限位/对准范围内，取消本次旋转", idx);
            return false;
        }
        if (!StartAxisSteps(idx, steps, d, interval_us)) {
            StopMotor(axis);
            return false;
        }
        started_axes = 1;
    }
    return started_axes > 0;
}

// ============================================================================
// 双轴按各自角度与方向同时启动
// ---------------------------------------------------------------------------
// 与 RotateAxis(Both) 的区别：允许水平/垂直角度与方向不同。
// 任何一轴启动失败会停止两轴并返回 false，避免只转一半。
// ============================================================================
bool StepperMotor::RotateDual(int h_angle, int h_dir, int v_angle, int v_dir) {
    if (!mcp_logic::IsValidAngle(h_angle) || !mcp_logic::IsValidAngle(v_angle)) {
        ESP_LOGE(TAG, "角度无效：必须为 1-360");
        return false;
    }
    if (IsBusy()) {
        ESP_LOGW(TAG, "有电机正忙，请稍后再试");
        return false;
    }
    if (rpm_ < 1 || rpm_ > 15) {
        ESP_LOGE(TAG, "转速无效：必须为 0-15RPM");
        return false;
    }

    const uint32_t interval_us = motor_logic::StepIntervalUs(rpm_);
    const int hd = mcp_logic::NormalizeDirection(h_dir);
    int vd = mcp_logic::NormalizeDirection(v_dir);

    // 水平轴按请求角度换算；垂直轴先做相对基准点 ±90° 软限位再换算
    const int h_steps = motor_logic::AngleToSteps(h_angle);
    float v_target = current_angle_[1] +
                     static_cast<float>(vd) * static_cast<float>(v_angle);
    const float v_clamped = motor_logic::ClampAxisTarget(1, v_target, reset_base_[1]);
    if (v_clamped != v_target) {
        ESP_LOGW(TAG, "RotateDual 垂直轴触发 ±90° 软限位：%.1f° -> %.1f°",
                 v_target, v_clamped);
        v_target = v_clamped;
    }
    const float v_delta = v_target - current_angle_[1];
    const int v_steps = static_cast<int>(
        std::lround(motor_logic::DegreesToStepsFloat(std::fabs(v_delta))));
    if (v_delta < 0.0f) vd = -1;

    if (!StartAxisSteps(0, h_steps, hd, interval_us) ||
        (v_steps > 0 && !StartAxisSteps(1, v_steps, vd, interval_us))) {
        StopMotor(Axis::Both);
        return false;
    }
    return true;
}

// ============================================================================
// NVS 角度存取 —— 对应 "NVS数据不存在，初始化当前角度为0" 日志
// ============================================================================
// ---------------------------------------------------------------------------
// NVS 键名表（命名空间 "moss_motor"）
//   angles      blob  当前水平/垂直角度 float[2]
//   reset_base  blob  复位基准点 float[2]
//   wake_angle  blob  唤醒姿态 float[2]
//   rpm         u8    转速 0~15
// 对应日志 "NVS数据不存在，初始化当前角度为0" / "Failed to save new motor state"。
// 读取失败时全部保持头文件里的默认值（角度 0、rpm 5），不阻断启动。
// ---------------------------------------------------------------------------
void StepperMotor::LoadFromNvs() {
    // 开机姿态固定为 0 度（不恢复上次断电角度）；唤醒姿态/复位基准/转速/对准阈值仍持久化。
    current_angle_[0] = 0.0f;
    current_angle_[1] = 0.0f;
    step_residual_[0] = 0.0f;
    step_residual_[1] = 0.0f;
    align_threshold_deg_ = motor_logic::kDefaultAlignThresholdDeg;
    nvs_handle_t handle;
    if (nvs_open("moss_motor", NVS_READONLY, &handle) == ESP_OK) {
        // 兼容旧固件：NVS 里可能残留 "angles"，这里刻意读取后丢弃，保证每次上电 0 度
        float ignored[2];
        size_t len = sizeof(ignored);
        nvs_get_blob(handle, "angles", ignored, &len);
        len = sizeof(reset_base_); nvs_get_blob(handle, "reset_base", reset_base_, &len);
        len = sizeof(wake_angle_); nvs_get_blob(handle, "wake_angle", wake_angle_, &len);
        nvs_get_u8(handle, "rpm", &rpm_);
        uint16_t align_x100 = 0;
        if (nvs_get_u16(handle, "align_x100", &align_x100) == ESP_OK) {
            align_threshold_deg_ = motor_logic::ClampAlignThreshold(
                static_cast<float>(align_x100) / 100.0f);
        }
        nvs_close(handle);
        ESP_LOGI(TAG, "NVS loaded: boot angle H=0.0 V=0.0, wake H=%.1f V=%.1f align=%.2f",
                 wake_angle_[0], wake_angle_[1], align_threshold_deg_);
    } else {
        ESP_LOGI(TAG, "NVS数据不存在，初始化当前角度为0");
    }
}

void StepperMotor::SaveToNvs() {
    nvs_handle_t handle;
    if (nvs_open("moss_motor", NVS_READWRITE, &handle) == ESP_OK) {
        nvs_set_blob(handle, "angles", current_angle_, sizeof(current_angle_));
        nvs_set_blob(handle, "reset_base", reset_base_, sizeof(reset_base_));
        nvs_set_blob(handle, "wake_angle", wake_angle_, sizeof(wake_angle_));
        nvs_set_u8(handle, "rpm", rpm_);
        nvs_set_u16(handle, "align_x100",
                    static_cast<uint16_t>(align_threshold_deg_ * 100.0f + 0.5f));
        esp_err_t err = nvs_commit(handle);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to save new motor state");
        }
        nvs_close(handle);
    }
}

// ============================================================================
// 辅助方法
// rpm=0 视为 1：原厂日志允许 "0-15RPM"，但 0 会让拍间隔除零，
// 故内部钳位到最低有效转速 1，与 MCP 工具的 0~15 描述保持兼容。
// ============================================================================
bool StepperMotor::SetSpeed(uint8_t rpm) {
    if (rpm > 15) return false;   // "转速无效：必须为0-15RPM"
    rpm_ = (rpm == 0) ? 1 : rpm;
    SaveToNvs();
    return true;
}

void StepperMotor::SetAlignThresholdDeg(float deg) {
    align_threshold_deg_ = motor_logic::ClampAlignThreshold(deg);
    SaveToNvs();
    ESP_LOGI(TAG, "对准停转阈值 -> %.2f°", align_threshold_deg_);
}

void StepperMotor::GetAngles(float& h, float& v) const {
    h = current_angle_[0];
    v = current_angle_[1];
}

void StepperMotor::GetResetAngles(float& h, float& v) const {
    h = reset_base_[0];
    v = reset_base_[1];
}

void StepperMotor::GetWakeAngles(float& h, float& v) const {
    h = wake_angle_[0];
    v = wake_angle_[1];
}

void StepperMotor::SaveAsReset(Axis axis) {
    if (axis == Axis::Both) {
        reset_base_[0] = current_angle_[0];
        reset_base_[1] = current_angle_[1];
    } else {
        int idx = (axis == Axis::Vertical) ? 1 : 0;
        reset_base_[idx] = current_angle_[idx];
    }
    SaveToNvs();
    ESP_LOGI(TAG, "已将当前位置设为复位基准点");
}

void StepperMotor::SaveAsWake(Axis axis) {
    // 修复：Axis::Both 时同时保存水平与垂直；原实现只写入索引 0。
    if (axis == Axis::Both) {
        wake_angle_[0] = current_angle_[0];
        wake_angle_[1] = current_angle_[1];
    } else {
        int idx = (axis == Axis::Vertical) ? 1 : 0;
        wake_angle_[idx] = current_angle_[idx];
    }
    SaveToNvs();
}

// ============================================================================
// 姿态预设（NVS 键 preset_0..preset_7，每个 blob = PresetRecord）
// ============================================================================
namespace {
struct PresetRecord {
    char name[16];
    float h;
    float v;
};

bool LoadPresetRecords(PresetRecord out[], int& count) {
    count = 0;
    nvs_handle_t h;
    if (nvs_open("moss_motor", NVS_READONLY, &h) != ESP_OK) return true;  // 无预设
    for (int i = 0; i < StepperMotor::kMaxPresets; ++i) {
        char key[16];
        snprintf(key, sizeof(key), "preset_%d", i);
        PresetRecord rec{};
        size_t len = sizeof(rec);
        if (nvs_get_blob(h, key, &rec, &len) == ESP_OK &&
            len == sizeof(rec) && rec.name[0] != '\0') {
            if (count < StepperMotor::kMaxPresets) out[count++] = rec;
        }
    }
    nvs_close(h);
    return true;
}

bool StorePresetRecords(const PresetRecord recs[], int count) {
    nvs_handle_t h;
    if (nvs_open("moss_motor", NVS_READWRITE, &h) != ESP_OK) return false;
    for (int i = 0; i < StepperMotor::kMaxPresets; ++i) {
        char key[16];
        snprintf(key, sizeof(key), "preset_%d", i);
        if (i < count) nvs_set_blob(h, key, &recs[i], sizeof(PresetRecord));
        else nvs_erase_key(h, key);
    }
    esp_err_t err = nvs_commit(h);
    nvs_close(h);
    return err == ESP_OK;
}

void CopyPresetName(char dst[16], const std::string& name) {
    size_t n = name.size();
    if (n > 15) n = 15;
    if (n > 0) std::memcpy(dst, name.data(), n);
    dst[n] = '\0';
}
}  // namespace

bool StepperMotor::RotateToAngles(float target_h, float target_v) {
    if (IsBusy()) {
        ESP_LOGW(TAG, "有电机正忙，请稍后再试");
        return false;
    }
    if (rpm_ < 1 || rpm_ > 15) return false;

    const uint32_t interval_us = motor_logic::StepIntervalUs(rpm_);
    bool any_started = false;

    for (int axis = 0; axis < 2; ++axis) {
        float target = (axis == 0) ? target_h : target_v;
        // 垂直轴相对复位基准点 ±90° 软限位（防止机构转坏）
        if (axis == 1) {
            const float clamped = motor_logic::ClampAxisTarget(1, target, reset_base_[1]);
            if (clamped != target) {
                ESP_LOGW(TAG, "垂直轴目标 %.2f° 超出 ±90° 限位（基准 %.1f°），钳位到 %.2f°",
                         target, reset_base_[1], clamped);
                target = clamped;
            }
        }
        const float delta = target - current_angle_[axis];
        // 对准停转：误差不超过可调阈值视为已对准，不驱动电机
        if (std::fabs(delta) <= align_threshold_deg_) continue;

        // 浮点增量：把角度差换算为浮点拍数，与上周期残留相加后拆出整拍，
        // 保证小角度连续指令（如追踪闭环每帧 0.1°）不会因取整被丢掉。
        const float steps_f = motor_logic::DegreesToStepsFloat(delta);
        const motor_logic::StepSplit split = motor_logic::SplitSteps(steps_f, step_residual_[axis]);
        step_residual_[axis] = split.residual;
        if (split.steps <= 0) continue;

        const int dir = delta >= 0.0f ? 1 : -1;
        if (!StartAxisSteps(axis, split.steps, dir, interval_us)) {
            // 已启动的轴一起停掉，避免半启动状态
            StopMotor(Axis::Both);
            return false;
        }
        any_started = true;
    }

    if (!any_started) {
        // 双轴均已对准：若绕组仍通电则立即断电，避免持续电流导致发热/空转嗡鸣
        hold_active_[0] = false;
        hold_active_[1] = false;
        if (!running_[0] && !running_[1] && coils_energized_) {
            ShiftOut(0x00);
            coils_energized_ = false;
        }
        return false;
    }
    return true;
}

bool StepperMotor::RotateToWakeAngle() {
    const float dh = wake_angle_[0] - current_angle_[0];
    const float dv = wake_angle_[1] - current_angle_[1];
    if (std::fabs(dh) < 0.5f && std::fabs(dv) < 0.5f) {
        ESP_LOGI(TAG, "已在唤醒姿态附近，无需转动");
        return false;
    }
    if (IsBusy()) {
        ESP_LOGW(TAG, "电机正忙，跳过唤醒姿态转动");
        return false;
    }
    bool ok = RotateToAngles(wake_angle_[0], wake_angle_[1]);
    ESP_LOGI(TAG, "唤醒姿态转动%s: H %.1f->%.1f V %.1f->%.1f",
             ok ? "启动" : "失败", current_angle_[0], wake_angle_[0],
             current_angle_[1], wake_angle_[1]);
    return ok;
}

StepperMotor::PresetResult StepperMotor::GoToReset(std::string& error) {
    if (IsBusy()) {
        error = "有电机正忙，请稍后再试";
        return PresetResult::kBusy;
    }
    // ---- 多级复位修复 ----
    // 一级：角度读数异常（NaN / 越界漂移）时先把角度校准到复位基准，清掉浮点残留，
    //       避免异常读数污染软限位与增量计算；
    bool repaired = false;
    for (int a = 0; a < 2; ++a) {
        if (!std::isfinite(current_angle_[a]) || std::fabs(current_angle_[a]) > 100000.0f) {
            current_angle_[a] = reset_base_[a];
            step_residual_[a] = 0.0f;
            repaired = true;
        }
    }
    if (repaired) {
        SaveToNvs();
        ESP_LOGW(TAG, "reset: invalid angle repaired to base H=%.2f V=%.2f",
                 current_angle_[0], current_angle_[1]);
    }
    const float dh = reset_base_[0] - current_angle_[0];
    const float dv = reset_base_[1] - current_angle_[1];
    if (std::fabs(dh) < 0.5f && std::fabs(dv) < 0.5f) {
        error = "云台已在复位基准点附近";
        return PresetResult::kAtTarget;
    }
    // 二级：正常旋转回基准点
    if (RotateToAngles(reset_base_[0], reset_base_[1])) return PresetResult::kOk;
    // 三级：启动失败时清空运动上下文 / 保持窗口后再试一次（空档期保持力矩由驱动层负责）
    ESP_LOGW(TAG, "reset: first attempt failed, retry after cleanup");
    StopMotor(Axis::Both);
    step_residual_[0] = 0.0f;
    step_residual_[1] = 0.0f;
    if (RotateToAngles(reset_base_[0], reset_base_[1])) return PresetResult::kOk;
    error = "复位旋转启动失败";
    return PresetResult::kFailed;
}

bool StepperMotor::SavePreset(const std::string& raw_name) {
    if (!mcp_logic::IsValidPresetName(raw_name)) return false;
    const std::string name = mcp_logic::Trim(raw_name);
    PresetRecord recs[StepperMotor::kMaxPresets];
    int count = 0;
    LoadPresetRecords(recs, count);

    int found = -1;
    for (int i = 0; i < count; ++i) {
        if (std::strcmp(recs[i].name, name.c_str()) == 0) { found = i; break; }
    }
    if (found < 0) {
        if (count >= StepperMotor::kMaxPresets) return false;
        found = count++;
        std::memset(&recs[found], 0, sizeof(PresetRecord));
        CopyPresetName(recs[found].name, name);
    }
    recs[found].h = current_angle_[0];
    recs[found].v = current_angle_[1];
    bool ok = StorePresetRecords(recs, count);
    if (ok) {
        ESP_LOGI(TAG, "preset '%s' saved (H=%.1f V=%.1f)", name.c_str(),
                 current_angle_[0], current_angle_[1]);
    }
    return ok;
}

bool StepperMotor::DeletePreset(const std::string& raw_name) {
    if (!mcp_logic::IsValidPresetName(raw_name)) return false;
    const std::string name = mcp_logic::Trim(raw_name);
    PresetRecord recs[StepperMotor::kMaxPresets];
    int count = 0;
    LoadPresetRecords(recs, count);

    PresetRecord kept[StepperMotor::kMaxPresets];
    int kept_count = 0;
    bool removed = false;
    for (int i = 0; i < count; ++i) {
        if (std::strcmp(recs[i].name, name.c_str()) == 0) {
            removed = true;
            continue;
        }
        if (kept_count < StepperMotor::kMaxPresets) kept[kept_count++] = recs[i];
    }
    if (!removed) return false;
    return StorePresetRecords(kept, kept_count);
}

StepperMotor::PresetResult StepperMotor::ApplyPreset(const std::string& raw_name,
                                                    std::string& error) {
    if (!mcp_logic::IsValidPresetName(raw_name)) {
        error = "预设名称无效：长度需为 1-15 个字符且不含控制字符";
        return PresetResult::kInvalidName;
    }
    const std::string name = mcp_logic::Trim(raw_name);
    PresetRecord recs[StepperMotor::kMaxPresets];
    int count = 0;
    LoadPresetRecords(recs, count);
    for (int i = 0; i < count; ++i) {
        if (std::strcmp(recs[i].name, name.c_str()) != 0) continue;
        if (IsBusy()) {
            error = "有电机正忙，请稍后再试";
            return PresetResult::kBusy;
        }
        const float dh = recs[i].h - current_angle_[0];
        const float dv = recs[i].v - current_angle_[1];
        if (std::fabs(dh) < 0.5f && std::fabs(dv) < 0.5f) {
            error = "已在预设姿态附近";
            return PresetResult::kAtTarget;
        }
        if (!RotateToAngles(recs[i].h, recs[i].v)) {
            error = "预设旋转启动失败";
            return PresetResult::kFailed;
        }
        return PresetResult::kOk;
    }
    error = "未找到该预设";
    return PresetResult::kNotFound;
}

std::string StepperMotor::ListPresetsJson() const {
    PresetRecord recs[StepperMotor::kMaxPresets];
    int count = 0;
    LoadPresetRecords(recs, count);
    cJSON* arr = cJSON_CreateArray();
    for (int i = 0; i < count; ++i) {
        cJSON* item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "name", recs[i].name);
        cJSON_AddNumberToObject(item, "horizontal", recs[i].h);
        cJSON_AddNumberToObject(item, "vertical", recs[i].v);
        cJSON_AddItemToArray(arr, item);
    }
    char* text = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    std::string out = text != nullptr ? text : "[]";
    if (text != nullptr) cJSON_free(text);
    return out;
}

StepperMotor::~StepperMotor() {
    StopMotor(Axis::Both);
    // 销毁 esp_timer（反编译 stopMotor 不做此步，因为固件常驻不退出；
    // 但 C++ 析构安全起见显式 delete）
    for (auto& h : step_timer_) {
        if (h != nullptr) { esp_timer_delete(h); h = nullptr; }
    }
}
