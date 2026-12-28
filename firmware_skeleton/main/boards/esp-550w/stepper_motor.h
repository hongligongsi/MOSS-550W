// ============================================================================
// 文件：stepper_motor.h
// 模块：74HC595 双轴步进电机驱动声明
// 职责：定义 StepperMotor 单例类、Axis 枚举、四相八拍相序表、NVS 键与全部公开方法，是姿态控制 MCP 工具与 Web 后台共用的硬件抽象层。
// 依据：反编译 FUN_4201d838(5,3,4) / FUN_4201d958(StepperMotor 构造) / FUN_4201dbe8(stopMotor) / FUN_4201b2e9(rotateAngle)；24BYJ48 减速步进电机规格。
// 依赖：driver/gpio.h、nvs.h、esp_timer.h、freertos/FreeRTOS.h。
// 注意：PHASE_SEQUENCE 为 constexpr 静态成员，须在 .cc 中给出定义（C++14 兼容要求）。
// ============================================================================
#ifndef STEPPER_MOTOR_H
#define STEPPER_MOTOR_H

// ============================================================================
// StepperMotor —— 74HC595D + 双 ULN2003 + 双 24BYJ48 步进电机驱动
// ----------------------------------------------------------------------------
// 反编译对照（550W固件V2.1完整反编译报告.md 第 5/7 章）：
//   FUN_4201d838(5,3,4)  HC595 单例构造(DS=5, SHCP=3, STCP=4) —— 与原理图一致
//   FUN_4201d958          StepperMotor 构造（调用上面的 HC595）
//   FUN_4201dbe8          stopMotor()：清标志 -> esp_timer_stop -> 4 相清零 -> 锁存 -> NVS 保存
//   FUN_4201b2e9          rotateAngle(angle)
//   FUN_4201ef04/f244     双电机同步/角度计算
//   日志："StepperMotor" / "HC595 singleton created" / "当前角度 ..."
//
// 硬件原理：3 根 GPIO 串行移位 8 位 -> HC595 并行输出 -> 两片 ULN2003
//           各驱动一组四相绕组（8 路刚好两组 x 4 相）。
// ============================================================================

#include <driver/gpio.h>
#include <esp_timer.h>
#include <cstdint>
#include <string>
#include "config.h"
#include "motor_logic.h"

class StepperMotor {
public:
    // 电机轴选择（水平/垂直/双轴），对应 rotate_horizontal/vertical/both
    enum class Axis : uint8_t { Horizontal = 0, Vertical = 1, Both = 2 };

    // 转向：-1 与 +1，含义依轴而定（见 report 第 7.3 节）
    static constexpr int DIR_NEG = -1;
    static constexpr int DIR_POS = 1;

private:
    // HC595 引脚（构造函数传入，默认用 config.h 的全局定义）
    gpio_num_t pin_ds_;
    gpio_num_t pin_shcp_;
    gpio_num_t pin_stcp_;

    // 运行状态（对应 stopMotor 清除的 flag）
    bool running_[2] = {false, false};       // [0]=水平 [1]=垂直
    esp_timer_handle_t step_timer_[2] = {nullptr, nullptr};

    // 角度记忆（NVS 持久化，掉电不丢失）
    float current_angle_[2] = {0.0f, 0.0f};
    float reset_base_[2] = {0.0f, 0.0f};     // 复位基准点
    float wake_angle_[2] = {0.0f, 0.0f};     // 唤醒姿态
    uint8_t rpm_ = 5;                         // 默认转速，反编译校验 1-15 RPM

    // HC595 底层：串行移入一个字节并锁存输出
    void ShiftOut(uint8_t data);

    // 四相八拍 / 四相四拍相序表（ULN2003 输出高电平导通）
    static constexpr uint8_t PHASE_SEQUENCE[8] = {
        0x01, 0x03, 0x02, 0x06, 0x04, 0x0C, 0x08, 0x09
    };

    // 从 NVS 加载/保存角度（对应 FUN_4201d698 / stopMotor 里的 nvs_set）
    void LoadFromNvs();
    void SaveToNvs();

    // 定时器回调：推进一步
    static void OnStepTimer(void* arg);

public:
    // 对应 FUN_4201d838：单例 HC595(DS, SHCP, STCP)
    StepperMotor(gpio_num_t ds = HC595_DS_PIN,
                 gpio_num_t shcp = HC595_SHCP_PIN,
                 gpio_num_t stcp = HC595_STCP_PIN);
    ~StepperMotor();

    // 单例访问（对应反编译里的 DAT_420022c4 单例指针）
    static StepperMotor& GetInstance();

    // 旋转指定角度，对应 FUN_4201b2e9 rotateAngle
    // 并发策略：水平/垂直轴可独立并发，仅在目标轴忙时拒绝；Both 要求两轴都空闲。
    bool RotateAxis(Axis axis, int angle, int direction);

    // 双轴按各自角度与方向同时启动（用于 rotate_both，避免半启动状态）
    bool RotateDual(int h_angle, int h_dir, int v_angle, int v_dir);

    // 停止电机，对应 FUN_4201dbe8 stopMotor
    void StopMotor(Axis axis);

    // 转速设置，对应 set_speed_both（校验 0-15 RPM）
    bool SetSpeed(uint8_t rpm);

    // 读取当前角度，对应 get_both_angles
    void GetAngles(float& horizontal, float& vertical) const;

    // 读取复位基准/唤醒姿态（供状态查询与回零提示）
    void GetResetAngles(float& horizontal, float& vertical) const;
    void GetWakeAngles(float& horizontal, float& vertical) const;

    // 当前转速（RPM），供配置导出与状态展示
    uint8_t GetSpeed() const { return rpm_; }

    // 保存基准/唤醒姿态，对应 save_current_as_reset / save_current_as_wake
    void SaveAsReset(Axis axis);
    void SaveAsWake(Axis axis);

    // 忙检测："有电机正忙，请稍后再试"
    bool IsBusy() const { return running_[0] || running_[1]; }

    // 指定轴是否正在旋转（电机占用状态）
    bool IsAxisBusy(Axis axis) const {
        if (axis == Axis::Both) return running_[0] || running_[1];
        return running_[axis == Axis::Vertical ? 1 : 0];
    }

    // 旋转到指定绝对姿态（两轴可同时、不同步数）
    // 垂直轴相对复位基准点自动 ±90° 软限位；误差不超过对准阈值时该轴跳过，
    // 两轴均对准且电机空闲时自动断电停止空转。
    bool RotateToAngles(float target_h, float target_v);

    // 对准停转阈值（度，0.05~2.0）：偏差 ≤ 阈值视为已对准，不再驱动电机
    void SetAlignThresholdDeg(float deg);
    float GetAlignThresholdDeg() const { return align_threshold_deg_; }

    // 旋转到已保存的唤醒姿态（wake_angle_）；已在目标附近返回 false 不动作
    bool RotateToWakeAngle();

    // 姿态预设应用结果（区分未找到/忙/已在目标附近/启动失败，便于 MCP 映射正确错误码）
    enum class PresetResult : uint8_t {
        kOk = 0,
        kInvalidName,
        kNotFound,
        kBusy,
        kAtTarget,
        kFailed,
    };

    // 旋转到已保存的复位基准点
    PresetResult GoToReset(std::string& error);

    // ---- 姿态预设管理（NVS 持久化，最多 8 个）----
    static constexpr int kMaxPresets = 8;
    bool SavePreset(const std::string& name);
    bool DeletePreset(const std::string& name);
    PresetResult ApplyPreset(const std::string& name, std::string& error);
    std::string ListPresetsJson() const;

private:
    // 启动单轴定时器（调用方负责校验空闲与步数）
    bool StartAxisSteps(int axis_idx, int steps, int direction, uint32_t interval_us);

    // 浮点拍数残留：把不足一拍的零头累积到下次移动，避免小角度指令被反复舍掉
    float step_residual_[2] = {0.0f, 0.0f};
    float align_threshold_deg_ = motor_logic::kDefaultAlignThresholdDeg;
    bool coils_energized_ = false;   // 当前绕组是否带电（对准停转时断电防空转）
    // 空档期保持力矩：一轴停下后短暂保持最后相序带电，防止云台在重力下溜位/丢步；
    // 超过保持窗口（或两轴都停且到期）再断电，避免绕组长期通电发热。
    bool hold_active_[2] = {false, false};
    static constexpr int64_t kHoldAfterStopUs = 600000;   // 600ms 保持窗口
};

#endif // STEPPER_MOTOR_H
