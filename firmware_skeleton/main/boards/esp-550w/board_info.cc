// ============================================================================
// 文件：board_info.cc
// 模块：硬件版本检测与板级配置校验实现
// 职责：eFuse/NVS 读取批次标记；按标记推断版本；用 config_validate 校验引脚表。
// 依赖：board_info.h、config.h、config_validate.h、esp_efuse.h、nvs.h、esp_log.h。
// 注意：eFuse 读取在已烧写/加密/未熔断场景都可能返回错误，全部容错回退，不阻断启动。
// ============================================================================
#include "board_info.h"
#include "config.h"
#include "config_validate.h"

#include <esp_efuse.h>
#include <esp_log.h>
#include <nvs.h>

#include <cstring>

#define TAG "BoardInfo"

std::string ReadBoardMarker() {
    // 1) eFuse BLOCK3 前 8 字节（出厂批次号，写入后不可擦除）
    uint8_t buf[8] = {};
    esp_err_t rc = esp_efuse_read_block(EFUSE_BLK3, buf, 0, sizeof(buf) * 8);
    if (rc == ESP_OK) {
        bool empty = true;
        for (size_t i = 0; i < sizeof(buf); ++i) {
            if (buf[i] != 0x00 && buf[i] != 0xFF) { empty = false; break; }
        }
        if (!empty) {
            char out[9] = {};
            size_t n = 0;
            while (n < sizeof(buf) && buf[n] >= 0x20 && buf[n] < 0x7F) {
                out[n] = static_cast<char>(buf[n]);
                ++n;
            }
            if (n > 0) return std::string(out);
        }
    }

    // 2) NVS factory/board_marker（开发阶段可由烧录工具/脚本写入）
    nvs_handle_t h;
    if (nvs_open("factory", NVS_READONLY, &h) == ESP_OK) {
        char val[32] = {};
        size_t len = sizeof(val);
        if (nvs_get_str(h, "board_marker", val, &len) == ESP_OK && val[0] != '\0') {
            nvs_close(h);
            return std::string(val);
        }
        nvs_close(h);
    }
    return std::string();
}

std::string DetectHardwareVersion() {
    const std::string marker = ReadBoardMarker();
    if (marker.empty()) return ESP550W_HW_VERSION;
    if (marker.find("V1") != std::string::npos) return "V1.0";
    if (marker.find("V2") != std::string::npos) return "V2.0";
    if (marker.find("V3") != std::string::npos) return "V3.0";
    return ESP550W_HW_VERSION;
}

bool ValidateAndLogBoardConfig() {
    config_validate::Pins pins;
    pins.i2c_scl = static_cast<int>(ESP550W_I2C_SCL_PIN);
    pins.i2c_sda = static_cast<int>(ESP550W_I2C_SDA_PIN);
    pins.hc595_ds = static_cast<int>(HC595_DS_PIN);
    pins.hc595_shcp = static_cast<int>(HC595_SHCP_PIN);
    pins.hc595_stcp = static_cast<int>(HC595_STCP_PIN);
    pins.ws_main = static_cast<int>(WS2812_MAIN_PIN);
    pins.ws_sub = static_cast<int>(WS2812_SUB_PIN);
    pins.vbat = static_cast<int>(VBAT_ADC_PIN);

    config_validate::Limits lim;
    lim.ws_main_count = WS2812_MAIN_COUNT;
    lim.ws_sub_count = WS2812_SUB_COUNT;
    lim.ws_max_total = 8;

    std::string err;
    if (!config_validate::Validate(pins, lim, err)) {
        ESP_LOGE(TAG, "Board config validation failed: %s", err.c_str());
        return false;
    }
    ESP_LOGI(TAG, "Board config OK: hw=%s marker=%s ws2812=%d+%d",
             DetectHardwareVersion().c_str(),
             ReadBoardMarker().empty() ? "(none)" : ReadBoardMarker().c_str(),
             WS2812_MAIN_COUNT, WS2812_SUB_COUNT);
    return true;
}
