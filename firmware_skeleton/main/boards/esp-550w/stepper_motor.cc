// ============================================================================
// 文件：stepper_motor.cc
// 模块：74HC595 双轴步进电机驱动实现
// 职责：通过 3 根 GPIO 串行驱动 74HC595 扩展出 8 相信号，控制两颗 24BYJ48；实现旋转、停止、转速、角度记忆（NVS）、复位/唤醒基准点保存。
// 依据：反编译 FUN_4201d838 / FUN_4201d958 / FUN_4201d8a0(锁存) / FUN_4201dbe8(stopMotor) / FUN_4201b2e9(rotateAngle)；日志串 "HC595 singleton created (gpio=%d,%d,%d)"、"NVS数据不存在，初始化当前角度为0"、"Failed to save new motor state"。
// 依赖：config.h、nvs_flash.h/nvs.h、freertos/task.h、esp_timer.h。
// 注意：本骨架用 vTaskDelay 同步发拍以便阅读；真机应改用 esp_timer 异步驱动（OnStepTimer 已预留），否则长时间旋转会阻塞 MCP 回调线程。
// ============================================================================
#include "stepper_motor.h"
#include <esp_log.h>
#include <nvs_flash.h>
#include <nvs.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#define TAG "StepperMotor"

// 四相八拍相序（对应 PHASE_SEQUENCE 定义；头文件里给出声明，这里补齐定义）
constexpr uint8_t StepperMotor::PHASE_SEQUENCE[8];

// 单例（对应反编译 DAT_420022c4）
static StepperMotor* g_stepper_instance = nullptr;

// ============================================================================
// 构造函数 —— 对应反编译 FUN_4201d838 + FUN_4201d958
// ============================================================================
StepperMotor::StepperMotor(gpio_num_t ds, gpio_num_t shcp, gpio_num_t stcp)
    : pin_ds_(ds), pin_shcp_(shcp), pin_stcp_(stcp) {
    // 配置 3 根 GPIO 为输出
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

    LoadFromNvs();
}

StepperMotor& StepperMotor::GetInstance() {
    if (g_stepper_instance == nullptr) {
        // 构造函数即完成 HC595 单例检查（FUN_4201d838）
        g_stepper_instance = new StepperMotor();
    }
    return *g_stepper_instance;
}

// ============================================================================
// HC595 串行移位 —— 8 位数据，MSB 先出
// 对应 stopMotor 里的 gpio_set_level 循环 + FUN_4201d8a0 锁存
// ============================================================================
// ---------------------------------------------------------------------------
// HC595 串行移位：8 位数据，MSB(D7) 先出
// 时序：SHCP 拉低 → DS 置位 → SHCP 拉高（上升沿把 DS 移入移位寄存器），
//       循环 8 次后 STCP 产生一个上升沿，把 8 位并行锁存到输出引脚。
// 为什么 MSB 先出：PHASE_SEQUENCE 的相位字节按 Q7..Q0 排列，先送高位
//       才能让第一个到达的位最终落在 Q7（两颗电机各占 4 相，共 8 相）。
// 对应反编译 stopMotor 里的 gpio_set_level 循环 + FUN_4201d8a0 锁存。
// ---------------------------------------------------------------------------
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
// 停止电机 —— 对应反编译 FUN_4201dbe8
// 原伪代码逻辑：清运行标志 -> esp_timer_stop -> 4 相逐相清零 -> 锁存 -> NVS 保存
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
    }

    // 4 相逐相清零（原伪代码 do-while 循环 4 次 gpio_set_level(...,0)）
    ShiftOut(0x00);
    ESP_LOGI(TAG, "Motor stopped, 当前角度 H=%.1f V=%.1f",
             current_angle_[0], current_angle_[1]);

    SaveToNvs();
}

// ============================================================================
// 旋转指定角度 —— 对应反编译 FUN_4201b2e9 rotateAngle
// 实际项目用 esp_timer 产生步进脉冲；这里给出骨架流程：
// 计算步数 -> 按相序表逐拍 ShiftOut -> 更新角度 -> NVS
// ============================================================================
// ---------------------------------------------------------------------------
// 旋转指定角度（对应反编译 FUN_4201b2e9 rotateAngle）
// 参数：axis      Horizontal=0 / Vertical=1 / Both=2
//       angle     1~360 度，越界返回 false 并打 "角度无效：必须为 1-360"
//       direction 正/负决定相序表正读或反读（正向 = 八拍 0→7，反向 = 7→0）
// 返回：true 完成；false 表示角度/转速非法或电机忙
// 步骤：合法性检查 → 计算步数 → 逐拍 ShiftOut → 更新角度 → NVS 落盘
// 步数换算：24BYJ48 减速比 1:64，八拍驱动下每转 4096 拍，
//           故 steps = angle * 4096 / 360。
// ---------------------------------------------------------------------------
bool StepperMotor::RotateAxis(Axis axis, int angle, int direction) {
    if (angle < 1 || angle > 360) {
        ESP_LOGE(TAG, "角度无效：必须为 1-360");
        return false;
    }
    if (IsBusy()) {
        ESP_LOGE(TAG, "有电机正忙，请稍后再试");
        return false;
    }
    if (rpm_ < 1 || rpm_ > 15) {
        ESP_LOGE(TAG, "转速无效：必须为 0-15RPM");
        return false;
    }

    int count = (axis == Axis::Both) ? 2 : 1;
    for (int i = 0; i < count; ++i) {
        int a = (axis == Axis::Both) ? i : ((axis == Axis::Vertical) ? 1 : 0);
        running_[a] = true;

        // 24BYJ48 减速比约 1:64，步距角 5.625/64 度（八拍）
        // 每转一圈需要 4096 拍，这里按角度换算
        int steps = static_cast<int>(angle * 4096.0f / 360.0f);
        ESP_LOGI(TAG, "Rotate axis=%d angle=%d dir=%d steps=%d", a, angle, direction, steps);

        for (int s = 0; s < steps; ++s) {
            uint8_t phase = PHASE_SEQUENCE[
                direction > 0 ? (s % 8) : ((8 - (s % 8)) % 8)];
            ShiftOut(phase);
            // 延迟由 rpm 决定：每拍间隔 = 60s / (rpm * 4096)
            vTaskDelay(pdMS_TO_TICKS(1000 / (rpm_ * 64)) + 1);
        }

        current_angle_[a] += direction * angle;
        running_[a] = false;
    }

    SaveToNvs();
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
    nvs_handle_t handle;
    if (nvs_open("moss_motor", NVS_READONLY, &handle) == ESP_OK) {
        size_t len = sizeof(current_angle_);
        nvs_get_blob(handle, "angles", current_angle_, &len);
        nvs_get_blob(handle, "reset_base", reset_base_, nullptr);
        nvs_get_blob(handle, "wake_angle", wake_angle_, nullptr);
        nvs_get_u8(handle, "rpm", &rpm_);
        nvs_close(handle);
        ESP_LOGI(TAG, "NVS loaded: angles H=%.1f V=%.1f",
                 current_angle_[0], current_angle_[1]);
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

// 其余方法（SetSpeed/GetAngles/SaveAsReset/SaveAsWake/OnStepTimer）
// 为骨架占位，实现模式与上面一致，可按反编译报告补全。
// rpm=0 视为 1：原厂日志允许 "0-15RPM"，但 0 会让拍间隔除零，
// 故内部钳位到最低有效转速 1，与 MCP 工具的 0~15 描述保持兼容。
bool StepperMotor::SetSpeed(uint8_t rpm) {
    if (rpm > 15) return false;   // "转速无效：必须为0-15RPM"
    rpm_ = (rpm == 0) ? 1 : rpm;
    SaveToNvs();
    return true;
}

void StepperMotor::GetAngles(float& h, float& v) {
    h = current_angle_[0];
    v = current_angle_[1];
}

void StepperMotor::SaveAsReset(Axis axis) {
    if (axis == Axis::Both) {
        reset_base_[0] = current_angle_[0]; reset_base_[1] = current_angle_[1];
    } else {
        reset_base_[(axis == Axis::Vertical) ? 1 : 0] =
            current_angle_[(axis == Axis::Vertical) ? 1 : 0];
    }
    SaveToNvs();
    ESP_LOGI(TAG, "已将当前位置设为复位基准点");
}

void StepperMotor::SaveAsWake(Axis axis) {
    wake_angle_[(axis == Axis::Vertical) ? 1 : 0] =
        current_angle_[(axis == Axis::Vertical) ? 1 : 0];
    SaveToNvs();
}

void StepperMotor::OnStepTimer(void* arg) {
    // 预留：由 esp_timer 异步驱动步进，避免阻塞 MCP 回调
    (void)arg;
}

StepperMotor::~StepperMotor() {
    StopMotor(Axis::Both);
}
