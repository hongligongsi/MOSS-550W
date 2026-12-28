// ============================================================================
// 文件：device_switches.cc
// 模块：屏幕 + 灯光总开关实现
// 职责：NVS 持久化（moss_sw / av_on）+ 同步驱动 MossOledDisplay 与 MossLedStrip。
// 依据：见 device_switches.h；NVS 键名在恢复出厂白名单中同步清理。
// 依赖：device_switches.h、moss_oled_display.h、ws2812_led.h、esp_log.h、nvs.h。
// 注意：ApplyToHardware() 可能被后台 HTTP 任务与 MCP 任务并发调用，使用互斥锁保护。
// ============================================================================
#include "device_switches.h"
#include "moss_oled_display.h"
#include "ws2812_led.h"

#include <esp_log.h>
#include <nvs.h>

#include <mutex>

#define TAG "DeviceSwitches"

namespace {
constexpr const char* kNs = "moss_sw";
constexpr const char* kKeyAvOn = "av_on";
std::mutex g_switch_mutex;
}  // namespace

DeviceSwitches& DeviceSwitches::GetInstance() {
    static DeviceSwitches instance;
    return instance;
}

void DeviceSwitches::Init() {
    std::lock_guard<std::mutex> lock(g_switch_mutex);
    if (initialized_) return;
    // 默认开启；NVS 中有记录则以用户上次设置为准
    enabled_ = true;
    nvs_handle_t h;
    if (nvs_open(kNs, NVS_READONLY, &h) == ESP_OK) {
        uint8_t v = 1;
        if (nvs_get_u8(h, kKeyAvOn, &v) == ESP_OK) enabled_ = (v != 0);
        nvs_close(h);
    }
    initialized_ = true;
    ApplyToHardware();
    ESP_LOGI(TAG, "screen+light master switch restored: %s", enabled_ ? "on" : "off");
}

bool DeviceSwitches::SetEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(g_switch_mutex);
    initialized_ = true;
    enabled_ = enabled;
    ApplyToHardware();

    // 持久化：命名空间 moss_sw 会在恢复出厂白名单里一并清理
    nvs_handle_t h;
    if (nvs_open(kNs, NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_u8(h, kKeyAvOn, enabled ? 1 : 0) == ESP_OK) {
            nvs_commit(h);
        }
        nvs_close(h);
    } else {
        ESP_LOGW(TAG, "NVS open failed, switch state not persisted");
    }
    ESP_LOGI(TAG, "screen+light master switch -> %s", enabled ? "on" : "off");
    return enabled_;
}

void DeviceSwitches::ApplyToHardware() {
    // 屏幕：关闭时强制熄屏并停止渲染；打开时唤醒重绘
    if (MossOledDisplay* oled = MossOledDisplay::GetActive()) {
        oled->SetMasterEnabled(enabled_);
    }
    // 灯链：两条 WS2812 一起受控（包括天眼红灯覆盖层）
    MossLedStrip::GetInstance().SetMasterEnabled(enabled_);
}
