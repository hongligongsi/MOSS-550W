// ============================================================================
// 文件：device_switches.h
// 模块：屏幕 + 灯光总开关
// 职责：提供整机「屏幕 + 全部灯光」统一开关的单例：同时控制 OLED 显示与两条
//       WS2812 灯链（状态灯带 + 眼睛灯带），状态写入 NVS（moss_sw/av_on），
//       重启后保持；软件已区分本机灯光与家居智能灯，本开关不会影响家庭设备。
// 依据：官方内测更新说明「屏幕 + 灯光总开关：一键关闭本机屏幕与全部灯光，
//       重启后保持；软件已区分本机灯光和家居智能灯光，不会误关家里设备」。
// 依赖：moss_oled_display.h、ws2812_led.h、nvs.h。
// 注意：Init() 必须在 OLED 与灯链初始化完成后调用；若屏幕初始化失败（NoDisplay）
//       仍可正常开关灯光；重复调用幂等。
// ============================================================================
#ifndef ESP_550W_DEVICE_SWITCHES_H
#define ESP_550W_DEVICE_SWITCHES_H

#include <cstdint>

class DeviceSwitches {
public:
    static DeviceSwitches& GetInstance();

    // 从 NVS 读取上次状态并应用到屏幕与灯链（开机调用一次）
    void Init();
    // 是否已初始化（未初始化时查询自动按 NVS 默认 true）
    bool IsInitialized() const { return initialized_; }

    // 总开关状态：true = 屏幕与灯光开启（默认），false = 全部关闭
    bool IsEnabled() const { return enabled_; }

    // 设置总开关：立即生效 + 持久化。返回最终状态，写 NVS 失败仍会生效（仅不持久化）
    bool SetEnabled(bool enabled);

private:
    DeviceSwitches() = default;
    DeviceSwitches(const DeviceSwitches&) = delete;
    DeviceSwitches& operator=(const DeviceSwitches&) = delete;

    void ApplyToHardware();

    bool enabled_ = true;
    bool initialized_ = false;
};

#endif  // ESP_550W_DEVICE_SWITCHES_H
