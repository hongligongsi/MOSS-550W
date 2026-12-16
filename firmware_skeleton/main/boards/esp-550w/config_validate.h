// ============================================================================
// 文件：config_validate.h
// 模块：板级配置静态校验（纯逻辑，可主机单测）
// 职责：校验引脚表无重复占用、WS2812 数量在合法范围、ADC 引脚有效等。
// 依据：Roadmap 第六阶段「增加配置文件校验」；ESP32-S3 引脚约束。
// 依赖：仅 C++ 标准库。
// ============================================================================
#ifndef ESP_550W_CONFIG_VALIDATE_H
#define ESP_550W_CONFIG_VALIDATE_H

#include <string>

namespace config_validate {

struct Pins {
    int i2c_scl = -1;
    int i2c_sda = -1;
    int hc595_ds = -1;
    int hc595_shcp = -1;
    int hc595_stcp = -1;
    int ws_main = -1;
    int ws_sub = -1;
    int vbat = -1;
};

struct Limits {
    int ws_main_count = 0;
    int ws_sub_count = 0;
    int ws_max_total = 8;     // 灯链总像素上限（与 MOSS_LED_MAX_PIXELS 保持一致）
    int gpio_max = 48;        // ESP32-S3 GPIO 上限
};

inline bool IsValidGpio(int pin, int gpio_max) {
    return pin >= 0 && pin <= gpio_max;
}

// 返回 true=通过；失败时 err 给出可读原因
inline bool Validate(const Pins& p, const Limits& lim, std::string& err) {
    const int all[] = { p.i2c_scl, p.i2c_sda, p.hc595_ds, p.hc595_shcp,
                        p.hc595_stcp, p.ws_main, p.ws_sub, p.vbat };
    for (int i = 0; i < 8; ++i) {
        if (!IsValidGpio(all[i], lim.gpio_max)) {
            err = "GPIO pin out of range: " + std::to_string(all[i]);
            return false;
        }
    }
    // I2C 时钟与数据不能同脚
    if (p.i2c_scl == p.i2c_sda) {
        err = "I2C SCL and SDA share the same GPIO";
        return false;
    }
    // 所有引脚两两互斥（灯链与其它外设不能复用同一 GPIO）
    for (int i = 0; i < 8; ++i) {
        for (int j = i + 1; j < 8; ++j) {
            if (all[i] == all[j]) {
                err = "GPIO pin conflict: " + std::to_string(all[i]);
                return false;
            }
        }
    }
    if (lim.ws_main_count <= 0 || lim.ws_sub_count <= 0) {
        err = "WS2812 chain count must be positive";
        return false;
    }
    if (lim.ws_main_count + lim.ws_sub_count > lim.ws_max_total) {
        err = "WS2812 total pixels exceed limit";
        return false;
    }
    return true;
}

}  // namespace config_validate

#endif // ESP_550W_CONFIG_VALIDATE_H
