// ============================================================================
// 文件：esp_550w_board.h
// 模块：板型主类声明
// 职责：声明 Esp550wBoard（继承框架 WifiBoard），列出全部 Board 纯虚接口的实现与私有初始化函数，是板型接入 xiaozhi-esp32 的契约文件。
// 依据：上游 main/boards/common/board.h、wifi_board.h 的真实虚函数签名；反编译板级初始化流程（I2C→显示→摄像头→按键→工具注册）。
// 依赖：board.h / wifi_board.h / display.h / button.h / led.h / assets/lang_config.h。
// 注意：新增虚函数或改签名会直接导致编译失败，须与上游 main 分支同步。
// ============================================================================
#ifndef ESP_550W_BOARD_H
#define ESP_550W_BOARD_H

// ============================================================================
// Esp550wBoard —— 流浪地球 550W (MOSS) 板级实现
// ----------------------------------------------------------------------------
// 对应反编译报告中的 C++ 类 Esp550wBoard（从 demangled 符号还原）。
// 继承 WifiBoard（框架提供的 WiFi 板基类），实现所有纯虚函数。
//
// 反编译对照（地址见 550W固件V2.1完整反编译报告.md）：
//   app_main FUN_420174e4 -> 板级初始化 -> 本类的构造流程
//   源码路径 ./main/boards/esp-550w/esp_550w_board.cc
// ============================================================================

#include "wifi_board.h"
#include "codecs/no_audio_codec.h"
#include "display/oled_display.h"
#include "ws2812_led.h"        // 550W 双灯链状态机（替换框架 SingleLed 占位）
#include "camera.h"
#include "button.h"
#include "config.h"

#include <driver/i2c_master.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>

class Esp550wBoard : public WifiBoard {
private:
    // I2C 总线句柄（OLED + OV2640 SCCB 共用）
    i2c_master_bus_handle_t i2c_bus_ = nullptr;

    // OLED 显示相关
    esp_lcd_panel_io_handle_t panel_io_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;
    Display* display_ = nullptr;

    // 摄像头（OV2640）
    Camera* camera_ = nullptr;

    // 按键（BOOT 用于配网/对话切换）
    Button boot_button_{BOOT_BUTTON_GPIO};

    // 分步初始化函数
    void InitializeI2c();
    void InitializeSsd1306Display();
    void InitializeCamera();
    void InitializeLed();        // 双灯链 WS2812 状态机（含天眼红灯覆盖层）
    void InitializeAdminServer();// 设备端后台管理界面（:8080 / moss-admin.local）
    void InitializeButtons();
    void InitializeMcpTools();   // 注册 21 个工具（姿态/天眼/OTA/激活）

public:
    Esp550wBoard();
    virtual ~Esp550wBoard() = default;

    // ---- Board 纯虚接口实现 ----
    virtual std::string GetBoardType() override { return ESP550W_BOARD_TYPE; }

    // 配网热点前缀：手机搜到的热点为 MOSS-550W-XXXX（XXXX = MAC 后 2 字节）
    // 依赖上游补丁 firmware_skeleton/patches/wifi-ap-ssid.patch（GetSsidPrefix 虚函数）
    virtual std::string GetSsidPrefix() const override { return "MOSS-550W"; }
    virtual AudioCodec* GetAudioCodec() override;
    virtual Display* GetDisplay() override { return display_; }
    virtual Camera* GetCamera() override { return camera_; }
    virtual Led* GetLed() override;

    // 电量检测：ADC1-CH7 分压采样（对应反编译的电源管理逻辑）
    virtual bool GetBatteryLevel(int& level, bool& charging, bool& discharging) override;

    // 芯片内部温度传感器（供 OLED 信息栏显示，如 "36C"）
    virtual bool GetTemperature(float& esp32temp) override;

    // 设备状态 JSON（电量 + 板型信息，供 self.get_device_status 工具用）
    virtual std::string GetDeviceStatusJson() override;

    // 唤醒词命中：云台转到已保存的唤醒姿态（开机默认 0 度）
    virtual void OnWakeWordDetected(const std::string& wake_word) override;
};

// 框架工厂宏：生成 create_board()，Board::GetInstance() 靠它构造本类实例
DECLARE_BOARD(Esp550wBoard);

#endif // ESP_550W_BOARD_H
