// ============================================================================
// 文件：esp_550w_board.cc
// 模块：板型主类实现
// 职责：按依赖顺序完成 I2C、SSD1306、OV2640、WS2812 灯链、后台服务器、按键、MCP 工具注册，并向框架返回音频编解码器、Led、电量与状态 JSON。
// 依据：反编译 app_main(FUN_420174e4) 的板级初始化序列；上游 bread-compact-wifi 板型的 SSD1306 接线方式；V3.0 用 NS4168 I2S 数字功放（无需 ES8311 等带 I2C 的 codec）。
// 依赖：本目录全部驱动模块 + application.h / mcp_server.h / system_reset.h / assets/lang_config.h / esp_lcd_panel_vendor.h。
// 注意：InitializeAdminServer() 在构造函数早期监听 :8080，但需等 WiFi 拿到 IP 才能访问；失败只打警告、不影响核心语音功能。
// ============================================================================
#include "esp_550w_board.h"
#include "application.h"
#include "mcp_server.h"
#include "system_reset.h"
#include "camera_ov2640.h"
#include "stepper_motor.h"
#include "moss_oled_display.h"
#include "camera_config.h"
#include "person_track.h"
#include "board_info.h"
#include "power_manager.h"
#include "time_sync.h"
#include "moss_mqtt.h"
#include "mcp_tools/mcp_stepper.h"
#include "mcp_tools/mcp_skyeye.h"
#include "mcp_tools/mcp_local_ota.h"
#include "mcp_tools/mcp_syskey.h"
#include "mcp_tools/mcp_motion.h"
#include "mcp_tools/mcp_device.h"
#include "device_switches.h"
#include "face_follow.h"
#include "admin_server.h"
#include "assets/lang_config.h"

#include <esp_log.h>
#include <esp_netif.h>
#include <esp_event.h>
#include <esp_adc/adc_oneshot.h>
#include <driver/temperature_sensor.h>
#include <esp_lcd_panel_vendor.h>
#include <driver/gpio.h>

#define TAG "Esp550wBoard"

// ============================================================================
// 1. I2C 总线初始化
// ----------------------------------------------------------------------------
// SSD1306 OLED 与 OV2640 的 SCCB 共用一条 I2C。
// 注意：OV2640 的 SCCB 严格说不是标准 I2C，共用时需确保地址不冲突
// （SSD1306=0x3C, OV2640=0x30/0x60）。
// ============================================================================
void Esp550wBoard::InitializeI2c() {
    i2c_master_bus_config_t bus_config = {
        .i2c_port = (i2c_port_t)0,
        .sda_io_num = ESP550W_I2C_SDA_PIN,
        .scl_io_num = ESP550W_I2C_SCL_PIN,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .intr_priority = 0,
        .trans_queue_depth = 0,
        .flags = { .enable_internal_pullup = 1 },  // 板上有 1k 外部上拉，这里可关
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_config, &i2c_bus_));
    ESP_LOGI(TAG, "I2C bus ready (SDA=%d, SCL=%d)",
             ESP550W_I2C_SDA_PIN, ESP550W_I2C_SCL_PIN);
}

// ============================================================================
// 2. SSD1306 OLED 显示初始化
// ----------------------------------------------------------------------------
// 与框架 bread-compact-wifi 板型同构，替换为 128x64 配置。
// 若初始化失败降级为 NoDisplay，保证无屏也能启动。
// ============================================================================
void Esp550wBoard::InitializeSsd1306Display() {
    esp_lcd_panel_io_i2c_config_t io_config = {
        .dev_addr = 0x3C,
        .scl_speed_hz = ESP550W_I2C_FREQ_HZ,
        .control_phase_bytes = 1,
        .dc_bit_offset = 6,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .flags = { .dc_low_on_data = 0, .disable_control_phase = 0 },
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(i2c_bus_, &io_config, &panel_io_));

    esp_lcd_panel_dev_config_t panel_config = {};
    panel_config.reset_gpio_num = GPIO_NUM_NC;
    panel_config.bits_per_pixel = 1;
    esp_lcd_panel_ssd1306_config_t ssd1306_config = {
        .height = static_cast<uint8_t>(DISPLAY_HEIGHT),
    };
    panel_config.vendor_config = &ssd1306_config;

    ESP_ERROR_CHECK(esp_lcd_new_panel_ssd1306(panel_io_, &panel_config, &panel_));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_));
    if (esp_lcd_panel_init(panel_) != ESP_OK) {
        ESP_LOGE(TAG, "SSD1306 init failed, fallback to NoDisplay");
        display_ = new NoDisplay();
        return;
    }
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel_, false));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_, true));
    // 自研 MOSS 界面：MOSS 眼睛动画 + 时间/温度/电量/IP + 状态表情 + 30s 熄屏
    display_ = new MossOledDisplay(panel_io_, panel_, DISPLAY_WIDTH, DISPLAY_HEIGHT,
                                   DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y);
    ESP_LOGI(TAG, "SSD1306 128x64 MOSS display ready");
}

// ============================================================================
// 3. OV2640 摄像头初始化
// ----------------------------------------------------------------------------
// 摄像头驱动封装在 camera_ov2640.h/cc，实现框架的 Camera 基类。
// 反编译里 self.camera.take_photo、"MossStreamServer" MJPEG 推流都依赖它。
// ============================================================================
void Esp550wBoard::InitializeCamera() {
    camera_ = new Ov2640Camera(i2c_bus_);
    if (camera_ == nullptr) {
        ESP_LOGE(TAG, "Camera init failed");
        return;
    }
    // 加载并应用可配置的摄像头参数（分辨率/帧率/画质，NVS 持久化）
    RegisterCameraInstance(static_cast<Ov2640Camera*>(camera_));
    CameraConfig::GetInstance().Load();
    CameraConfig::GetInstance().ApplyToCurrent();
    // 天眼 MCP 与 Web 后台共享同一摄像头实例，避免两个入口分别初始化 esp32-camera。
    SetSkyEyeCamera(static_cast<Ov2640Camera*>(camera_));
    // 人形追踪复用同一摄像头：抓帧走"复制后立即归还 fb"，与推流互不长期占用。
    // 追踪任务默认不启动，由用户通过 Web 后台 /api/track 或 MCP 工具开启。
    PersonTrack::GetInstance().BindCamera(static_cast<Ov2640Camera*>(camera_));
    // 人脸跟随服务复用同一摄像头（默认不启动，由后台或 MCP 开启）
    FaceFollow::GetInstance().BindCamera(static_cast<Ov2640Camera*>(camera_));
#if TRACK_DEFAULT_ENABLED
    PersonTrack::GetInstance().Start();
#endif
}

// ============================================================================
// 4. 按键初始化
// ----------------------------------------------------------------------------
// BOOT 单击：Starting 状态进配网，否则切换对话（框架标准行为）。
// ============================================================================
// ============================================================================
// 4.5 设备端后台管理服务器（:8080，独立于原厂 :80 配网/OTA）
// ----------------------------------------------------------------------------
// 必须在 WiFi 连接建立后才可访问；服务器本身在启动时就监听，
// 设备拿到 IP 后浏览器打开 http://moss-admin.local 或 IP:8080。
// 失败不影响核心语音功能，仅打印警告。
// ============================================================================
void Esp550wBoard::InitializeAdminServer() {
    esp_err_t err = AdminServer::GetInstance().Start(8080);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Admin server unavailable (0x%x), voice features unaffected", err);
    }
}

// ============================================================================
// 4. 按键初始化
// ============================================================================
void Esp550wBoard::InitializeButtons() {
    boot_button_.OnClick([this]() {
        auto& app = Application::GetInstance();
        if (app.GetDeviceState() == kDeviceStateStarting) {
            EnterWifiConfigMode();
            return;
        }
        app.ToggleChatState();
    });
}

// ============================================================================
// 5. MCP 工具注册（21 个）
// ----------------------------------------------------------------------------
// 分 5 组，与反编译第八章完全对应：
//   设备基础(4) + 姿态控制(7) + 天眼(4) + 本地OTA(2) + 激活(2) + 其他(2)
// 注意：内置工具（set_volume/亮度/主题/take_photo）由框架 AddCommonTools()
//       自动注册，这里只注册 550W 专有工具。
// ============================================================================
void Esp550wBoard::InitializeMcpTools() {
    ESP_LOGI(TAG, "Registering 550W-specific MCP tools...");

    // 姿态控制 7 个 + 设备基础中的电机相关（FUN_4201f5a8）
    RegisterStepperTools();      // get_both_angles / rotate_horizontal / rotate_vertical
                                 // rotate_both / save_*_reset / save_*_wake / set_speed_both

    // 天眼视频 4 个（FUN_42020610）
    RegisterSkyEyeTools();       // self.SkyEye.start/stop/get_status/get_ip

    // 本地 OTA 2 个（FUN_4201b954）
    RegisterLocalOtaTools();     // self.LocalOTA.start/stop（需二次确认）

    // 激活管理 2 个（FUN_4201cd48）
    RegisterSysKeyTools();       // check_device_activation / activate_device

    // 其他：播报时间、verifyUserPwd（FUN_42021094）
    RegisterMotionTools();       // self.system.announce_time / verifyUserPwd

    // 设备级：屏幕+灯光总开关、人脸跟随服务（官方内测版新增能力）
    RegisterDeviceSwitchTools(); // self.device.set_av
    RegisterFaceFollowTools();   // self.FaceFollow.start/stop/get_status/set_params/reset_params

    // 打印工具清单自检（框架提供 LogToolInventory；17 专有 + 4 内置 = 21）
    McpServer::GetInstance().LogToolInventory();
}

// ============================================================================
// 构造函数：按依赖顺序初始化
// ----------------------------------------------------------------------------
// 顺序对应反编译的板级初始化流程：I2C -> 显示 -> 摄像头 -> 按键 -> 工具
// ============================================================================
// ---------------------------------------------------------------------------
// 构造顺序严格对应反编译 app_main 的板级初始化流程（FUN_420174e4）：
//   I2C → 显示 → 摄像头 → 灯链 → 后台服务 → 按键 → MCP 工具
// 灯链刻意早于工具注册：启动阶段即可用蓝闪反馈状态；
// 后台服务失败只告警，不影响语音主流程（见 InitializeAdminServer）。
// ---------------------------------------------------------------------------
Esp550wBoard::Esp550wBoard() {
    // 网络栈与事件循环必须先于任何 socket/事件注册启动：
    //   esp_netif_init() 会拉起 lwIP tcpip 线程（幂等，重复调用无副作用）；
    //   esp_event_loop_create_default() 已创建时返回 ESP_ERR_INVALID_STATE，忽略即可。
    // 后续 WifiManager 初始化时两者都会安全跳过（它显式容忍 INVALID_STATE）。
    // 否则后台 httpd_start() 建 socket 会触发 tcpip mbox 断言重启，
    // TimeSync 的 IP_EVENT 注册也会因默认事件循环不存在而静默失败。
    esp_netif_init();
    esp_event_loop_create_default();

    // 启动先做板级配置校验（引脚冲突/灯链数量），失败只告警不阻断启动
    ValidateAndLogBoardConfig();
    // 时区/SNTP 配置先加载：OLED 时间、日志本地时间都依赖 TZ
    TimeSync::GetInstance().Init();
    InitializeI2c();
    InitializeSsd1306Display();
    InitializeCamera();
    InitializeLed();          // 灯链独立于摄像头，越早点亮越能反馈启动状态
    // 屏幕 + 灯光总开关：读取 NVS 上次状态并应用到 OLED 与两条灯链（重启保持）
    DeviceSwitches::GetInstance().Init();
    InitializeAdminServer();  // 后台管理界面（:8080）
    InitializeButtons();
    InitializeMcpTools();
    // MQTT / Home Assistant Discovery：此时灯链、摄像头、追踪均已初始化
    MossMqtt::GetInstance().Init();

    // 开机确认：若当前运行的是刚 OTA 升级上来、尚未确认的固件，
    // 标记为有效并取消 bootloader 的自动回滚（失败不影响运行）。
    LocalOtaConfirmBoot();
}

// ============================================================================
// 音频：NoAudioCodecSimplex（I2S 直连，无外置 codec 芯片）
// ----------------------------------------------------------------------------
// V1.0 用 MAX98357，V3.0 换 NS4168，但两者都是 I2S 数字功放，
// 无需 ES8311 这类带 I2C 控制的 codec，故走 Simplex 直连模式。
// ============================================================================
AudioCodec* Esp550wBoard::GetAudioCodec() {
#ifdef AUDIO_I2S_METHOD_SIMPLEX
    static NoAudioCodecSimplex audio_codec(
        AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
        AUDIO_I2S_SPK_GPIO_BCLK, AUDIO_I2S_SPK_GPIO_LRCK, AUDIO_I2S_SPK_GPIO_DOUT,
        AUDIO_I2S_MIC_GPIO_SCK,  AUDIO_I2S_MIC_GPIO_WS,    AUDIO_I2S_MIC_GPIO_DIN);
#else
    static NoAudioCodecDuplex audio_codec(
        AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
        AUDIO_I2S_GPIO_BCLK, AUDIO_I2S_GPIO_WS, AUDIO_I2S_GPIO_DOUT, AUDIO_I2S_GPIO_DIN);
#endif
    return &audio_codec;
}

// ============================================================================
// LED：双灯链 WS2812 灯效状态机（已替换 SingleLed 占位）
// ----------------------------------------------------------------------------
// 主链 GPIO48×4 + 子链 GPIO7×2，三层效果：
//   设备状态层（框架 OnStateChanged）
//   ← 瞬态层（Pulse / PlayEffect）
//   ← 天眼红灯覆盖层（SetRedBreathLevel，反编译 FUN_4201b418）
// ============================================================================
void Esp550wBoard::InitializeLed() {
    MossLedStrip::GetInstance().Init(
        static_cast<gpio_num_t>(WS2812_MAIN_PIN), WS2812_MAIN_COUNT,
        static_cast<gpio_num_t>(WS2812_SUB_PIN),  WS2812_SUB_COUNT);
}

// 返回 MossLedStrip 单例（替换上游默认的 SingleLed）。
// 框架在设备状态变化时自动调用其 OnStateChanged()，
// 因此灯效状态机无需额外接线即可跟随启动/配网/聆听/说话/待机切换。
Led* Esp550wBoard::GetLed() {
    return &MossLedStrip::GetInstance();
}

// ============================================================================
// 电量检测：ADC1-CH7 (GPIO8)
// ----------------------------------------------------------------------------
// 100k+100k 分压 -> 原始电压 = adc * ratio / 4095 * 3.3
// 18650: 3.0V(空) ~ 4.2V(满) -> 线性映射到 0-100%
// charging/discharging 由 TP4057 的 CHRG 脚决定（V3.0 新增，
// 本骨架未接该 GPIO，默认 false，保留接口供扩展）。
// ============================================================================
bool Esp550wBoard::GetBatteryLevel(int& level, bool& charging, bool& discharging) {
    return PowerManager::GetInstance().ReadBatteryLevel(level, charging, discharging);
}

// ============================================================================
// 芯片温度：ESP32-S3 内置温度传感器（OLED 顶部信息栏显示）
// ----------------------------------------------------------------------------
// 首次调用时安装并使能传感器；范围 -10~80℃ 覆盖机内工作温度。
// 读取失败返回 false，界面显示 "--C"，不影响其它功能。
// ============================================================================
bool Esp550wBoard::GetTemperature(float& esp32temp) {
    static temperature_sensor_handle_t tsens = nullptr;
    if (tsens == nullptr) {
        temperature_sensor_config_t cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
        if (temperature_sensor_install(&cfg, &tsens) != ESP_OK) {
            ESP_LOGW(TAG, "Temperature sensor install failed");
            return false;
        }
        temperature_sensor_enable(tsens);
    }
    return temperature_sensor_get_celsius(tsens, &esp32temp) == ESP_OK;
}

// ============================================================================
// 设备状态 JSON：追加 550W 特有字段
// ============================================================================
std::string Esp550wBoard::GetDeviceStatusJson() {
    std::string base = WifiBoard::GetDeviceStatusJson();
    // 基类已含 system/network/volume 等，这里可追加电机角度、电量等
    // 完整实现见反编译 GetDeviceStatusJson；骨架保留基础行为
    return base;
}

// ============================================================================
// 唤醒回调：云台转到已保存的唤醒姿态
// ----------------------------------------------------------------------------
// 规则：
//   - 开机姿态固定 0 度（StepperMotor::LoadFromNvs 不恢复上次断电角度）；
//   - 唤醒词命中时转到 NVS 保存的 wake_angle_（通过 self.motion.save_current_as_wake 保存）；
//     若从未保存过唤醒姿态，wake_angle_ 默认 {0,0}，即保持 0 度不动作；
//   - 电机忙（如正在追踪/手动旋转）时跳过本次，不打断正在进行的动作。
// ============================================================================
void Esp550wBoard::OnWakeWordDetected(const std::string& wake_word) {
    ESP_LOGI(TAG, "Wake word '%s' detected: moving gimbal to wake angle", wake_word.c_str());
    StepperMotor::GetInstance().RotateToWakeAngle();
}
