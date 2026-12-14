// ============================================================================
// 文件：power_manager.cc
// 模块：电池电量检测实现
// 职责：用 ADC1-CH7(GPIO8) 单次采样，经 12dB 衰减、12 位精度换算电压，按分压比还原电池电压，再把 3.0~4.2V 线性映射为 0~100%。
// 依据：原理图 100k+100k 分压（VBAT_DIVIDER_RATIO=2）；ESP32-S3 ADC1 在 WiFi 开启时可用，ADC2 不可用。
// 依赖：config.h、esp_adc/adc_oneshot.h、esp_adc/adc_cali*.h。
// 注意：当前用线性近似而非 esp_adc_cali 校准曲线，误差约 ±5%；量产应启用 ADC 校准并用锂电放电曲线做分段映射。
// ============================================================================
#include "power_manager.h"
#include "config.h"
#include <esp_log.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>

#define TAG "PowerManager"

static PowerManager* g_instance = nullptr;

PowerManager& PowerManager::GetInstance() {
    if (g_instance == nullptr) {
        g_instance = new PowerManager();
    }
    return *g_instance;
}

PowerManager::PowerManager() {
    // 初始化 ADC1 单次转换（GPIO8 = ADC1_CH7）
    adc_oneshot_unit_init_cfg_t init_config = {
        .unit_id = ADC_UNIT_1,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    adc_oneshot_unit_handle_t handle;
    if (adc_oneshot_new_unit(&init_config, &handle) == ESP_OK) {
        adc_oneshot_chan_cfg_t chan_config = {
            .atten = ADC_ATTEN_DB_12,       // 12dB 衰减，量程约 0-3.3V
            .bitwidth = ADC_BITWIDTH_12,    // 12 位，0-4095
        };
        if (adc_oneshot_config_channel(handle, VBAT_ADC_CHANNEL, &chan_config) == ESP_OK) {
            adc_handle_ = handle;
            initialized_ = true;
            ESP_LOGI(TAG, "ADC1-CH7 (GPIO8) ready for battery monitoring");
            return;
        }
        adc_oneshot_del_unit(handle);
    }
    ESP_LOGE(TAG, "Battery ADC init failed");
}

// ---------------------------------------------------------------------------
// 读取电池电压（毫伏）
// 流程：ADC1-CH7 单次采样 → raw(0~4095) → adc_mv = raw*3300/4095
//       → 乘分压比 VBAT_DIVIDER_RATIO(100k/100k=2) 与校准系数
// 返回：0 表示未初始化或读取失败；调用方需判 0 后再使用
// 注意：12dB 衰减对应满量程约 3.3V（经校准后实际约 3.1~3.9V 区间线性），
//       ESP32 ADC 本身非线性，量产请用 esp_adc_cali 曲线校准替代线性近似。
// ---------------------------------------------------------------------------
int PowerManager::ReadBatteryMv() {
    if (!initialized_) return 0;
    int raw = 0;
    if (adc_oneshot_read((adc_oneshot_unit_handle_t)adc_handle_,
                         VBAT_ADC_CHANNEL, &raw) != ESP_OK) {
        return 0;
    }
    // 简易换算：12 位 / 3.3V 基准
    // 注意：ESP32 ADC 非线性，精确值需 esp_adc_cali 校准；骨架用线性近似
    int adc_mv = raw * 3300 / 4095;
    // 分压还原（100k/100k -> 2 倍）
    return static_cast<int>(adc_mv * VBAT_DIVIDER_RATIO * BATTERY_ADC_CALIBRATION);
}

// ---------------------------------------------------------------------------
// 电量百分比与充放电状态（实现 Board::GetBatteryLevel 的底层）
// 输出参数：level 0~100；charging/discharging 布尔标志
// 映射：18650 锂电 3.0V(空) ~ 4.2V(满) 线性插值，区间外钳位
// 返回：false 表示采样失败（此时 level=0、两个标志均为 false）
// 注意：TP4057 的 CHRG 脚在 V3.0 上有引出，但本骨架未接线，
//       故 charging 恒 false、discharging 恒 true，保留接口供后续扩展。
// ---------------------------------------------------------------------------
bool PowerManager::ReadBatteryLevel(int& level, bool& charging, bool& discharging) {
    int mv = ReadBatteryMv();
    if (mv == 0) {
        level = 0;
        charging = discharging = false;
        return false;
    }
    // 18650 锂电：3.0V(0%) ~ 4.2V(100%) 线性映射
    if (mv <= 3000) {
        level = 0;
    } else if (mv >= 4200) {
        level = 100;
    } else {
        level = (mv - 3000) * 100 / 1200;
    }

    // TP4057 CHRG 状态脚本骨架未接线，默认按放电处理
    charging = false;
    discharging = true;

    ESP_LOGD(TAG, "Battery %dmV -> %d%%", mv, level);
    return true;
}
