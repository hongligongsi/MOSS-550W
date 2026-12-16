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
    int remaining_steps = 0;   // 剩余要发的拍数
    int phase_idx = 0;         // 当前在 8 拍相序表中的索引
    int direction = 1;         // 正或负（决定相序表正读还是反读）
    int total_steps = 0;       // 本次旋转总步数（用于日志）
    bool save_on_done = true;  // 完成时是否落盘 NVS
} g_step_ctx[2];
}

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
        // 保险：可能 StopMotor 在 timer 触发间隙里清了标志
        if (self.step_timer_[axis]) esp_timer_stop(self.step_timer_[axis]);
        return;
    }

    // 1. 发一拍（按方向决定相序表正向还是反向）
    uint8_t phase = self.PHASE_SEQUENCE[
        ctx.direction > 0 ? (ctx.phase_idx % 8)
                         : ((8 - (ctx.phase_idx % 8)) % 8)];

    // 两颗电机各占 HC595 的 4 相：水平轴走 Q3..Q0（低 4 位），垂直轴走 Q7..Q4（高 4 位）
    // 另一轴当前没在转，高/低位保持 0 → 每拍只给一轴通电
    uint8_t out = 0;
    if (axis == 0) out = phase & 0x0F;
    else           out = phase << 4;
    self.ShiftOut(out);

    // 2. 更新拍索引 + 剩余步数
    ctx.phase_idx++;
    ctx.remaining_steps--;

    if (ctx.remaining_steps <= 0) {
        // 3. 完成：停止 timer，更新角度，落盘
        if (self.step_timer_[axis]) esp_timer_stop(self.step_timer_[axis]);
        self.running_[axis] = false;

        // 角度换算：steps / 4096 * 360 度（24BYJ48 每圈 4096 拍）
        float delta = static_cast<float>(ctx.total_steps) * 360.0f / 4096.0f;
        delta *= ctx.direction;
        self.current_angle_[axis] += delta;

        if (ctx.save_on_done) self.SaveToNvs();
        ESP_LOGI(TAG, "Motor axis %d done: angle=%.1f", axis, self.current_angle_[axis]);

        // 4. 若双轴都完成，清 busy 标志（由 RotateAxis 或外部轮询 IsBusy 查询）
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
        // 重置上下文
        g_step_ctx[a].remaining_steps = 0;
        g_step_ctx[a].phase_idx = 0;
    }

    // 4 相逐相清零（反编译 do-while 循环 4 次 gpio_set_level(...,0)）
    ShiftOut(0x00);
    ESP_LOGI(TAG, "Motor stopped, 当前角度 H=%.1f V=%.1f",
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
    ctx.direction = direction < 0 ? -1 : 1;
    ctx.phase_idx = 0;
    ctx.save_on_done = true;

    running_[axis_idx] = true;
    ESP_LOGI(TAG, "Start step motor: axis=%d steps=%d dir=%d interval=%uus rpm=%u",
             axis_idx, steps, ctx.direction, interval_us, rpm_);

    if (step_timer_[axis_idx] == nullptr) {
        running_[axis_idx] = false;
        ctx.remaining_steps = 0;
        return false;
    }
    esp_err_t rc = esp_timer_start_periodic(step_timer_[axis_idx], interval_us);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "esp_timer_start_periodic failed: 0x%x, axis=%d", rc, axis_idx);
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
    const int steps = motor_logic::AngleToSteps(angle);
    const int dir = mcp_logic::NormalizeDirection(direction);

    int started_axes = 0;
    if (axis == Axis::Both) {
        if (!StartAxisSteps(0, steps, dir, interval_us) ||
            !StartAxisSteps(1, steps, dir, interval_us)) {
            StopMotor(Axis::Both);
            return false;
        }
        started_axes = 2;
    } else {
        const int idx = (axis == Axis::Vertical) ? 1 : 0;
        if (!StartAxisSteps(idx, steps, dir, interval_us)) {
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
    const int h_steps = motor_logic::AngleToSteps(h_angle);
    const int v_steps = motor_logic::AngleToSteps(v_angle);
    const int hd = mcp_logic::NormalizeDirection(h_dir);
    const int vd = mcp_logic::NormalizeDirection(v_dir);

    if (!StartAxisSteps(0, h_steps, hd, interval_us) ||
        !StartAxisSteps(1, v_steps, vd, interval_us)) {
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
    // 开机姿态固定为 0 度（不恢复上次断电角度）；唤醒姿态/复位基准/转速仍持久化。
    current_angle_[0] = 0.0f;
    current_angle_[1] = 0.0f;
    nvs_handle_t handle;
    if (nvs_open("moss_motor", NVS_READONLY, &handle) == ESP_OK) {
        // 兼容旧固件：NVS 里可能残留 "angles"，这里刻意读取后丢弃，保证每次上电 0 度
        float ignored[2];
        size_t len = sizeof(ignored);
        nvs_get_blob(handle, "angles", ignored, &len);
        len = sizeof(reset_base_); nvs_get_blob(handle, "reset_base", reset_base_, &len);
        len = sizeof(wake_angle_); nvs_get_blob(handle, "wake_angle", wake_angle_, &len);
        nvs_get_u8(handle, "rpm", &rpm_);
        nvs_close(handle);
        ESP_LOGI(TAG, "NVS loaded: boot angle H=0.0 V=0.0, wake H=%.1f V=%.1f",
                 wake_angle_[0], wake_angle_[1]);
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
        const float target = (axis == 0) ? target_h : target_v;
        const float delta = target - current_angle_[axis];
        // 按 motor_logic 的每圈 4096 拍换算（四舍五入，避免小角度漏转）
        const int steps = static_cast<int>(std::fabs(delta) * 4096.0f / 360.0f + 0.5f);
        if (steps <= 0) continue;
        const int dir = delta >= 0.0f ? 1 : -1;
        if (!StartAxisSteps(axis, steps, dir, interval_us)) {
            // 已启动的轴一起停掉，避免半启动状态
            StopMotor(Axis::Both);
            return false;
        }
        any_started = true;
    }
    return any_started;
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
    const float dh = reset_base_[0] - current_angle_[0];
    const float dv = reset_base_[1] - current_angle_[1];
    if (std::fabs(dh) < 0.5f && std::fabs(dv) < 0.5f) {
        error = "云台已在复位基准点附近";
        return PresetResult::kAtTarget;
    }
    if (!RotateToAngles(reset_base_[0], reset_base_[1])) {
        error = "复位旋转启动失败";
        return PresetResult::kFailed;
    }
    return PresetResult::kOk;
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
