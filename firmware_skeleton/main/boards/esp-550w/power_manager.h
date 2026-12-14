// ============================================================================
// 文件：power_manager.h
// 模块：电池电量检测声明
// 职责：定义 PowerManager 单例，声明电压毫伏读取与电量百分比/充放电状态查询接口。
// 依据：《550W电路原理图分析.md》TP4057 充电 + 100k/100k 分压采样；固件 V2.1 更新日志新增「电量监测」。
// 依赖：esp_adc/adc_oneshot.h、esp_adc/adc_cali.h；Board::GetBatteryLevel 接口。
// 注意：TP4057 的 CHRG 脚在 V3.0 上有引出，但本骨架未接线，charging 恒为 false。
// ============================================================================
#ifndef POWER_MANAGER_H
#define POWER_MANAGER_H

// ============================================================================
// PowerManager —— 电源管理 / 电池电量检测
// ----------------------------------------------------------------------------
// 对应 V2.1 固件更新日志："新增电源管理和电池电量监测"。
// 反编译里电源管理相关：屏蔽低电量弹窗、ADC 采样、NVS 状态。
//
// 硬件（原理图 2.3 节）：
//   VBAT -> 100k(R6) + 100k(R7) 分压 -> GPIO08 / ADC1-CH7
//   刻意用 ADC1 而非 ADC2，因为 ADC2 与 WiFi 不能同时使用。
//   V3.0 新增 TP4057 充电管理（CHRG 脚可接 GPIO 读充电状态，本骨架预留）。
// ============================================================================

#include <cstdint>

class PowerManager {
public:
    static PowerManager& GetInstance();

    // 读取电量：level=0-100, charging/discharging 由 TP4057 CHRG 脚判定
    bool ReadBatteryLevel(int& level, bool& charging, bool& discharging);

    // 原始 ADC 读数（电压 mV），便于调试校准
    int ReadBatteryMv();

private:
    PowerManager();
    void* adc_handle_ = nullptr;   // adc_oneshot_unit_handle_t，避免引入头文件依赖
    bool initialized_ = false;
};

#endif // POWER_MANAGER_H
