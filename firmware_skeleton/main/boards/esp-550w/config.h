// ============================================================================
// 文件：config.h
// 模块：板级引脚与外设常量
// 职责：集中定义 ESP32-S3-WROOM-1-N16R8 的全部 GPIO 映射、电平参数与板型标识，是所有驱动文件唯一的常量来源，避免引脚号散落各处。
// 依据：《550W电路原理图分析.md》三板 GPIO 映射 + Ghidra 反编译 FUN_4201d838(5,3,4)（HC595 DS/SHCP/STCP）双重印证；VBAT 选 ADC1-CH7(GPIO8) 是为避开与 WiFi 共用的 ADC2。
// 依赖：driver/gpio.h、esp_adc；被 board/stepper/power/camera/led 全部包含。
// 注意：改引脚前务必同时核对原理图与 BOM；ADC2 在 WiFi 开启时读数无效，禁止把 VBAT 挪到 ADC2。
// ============================================================================
#ifndef ESP_550W_CONFIG_H
#define ESP_550W_CONFIG_H

// 头文件自包含：本文件大量使用 GPIO_NUM_x 常量，必须显式引入其定义。
// 之前依赖包含方先 include 其它头文件间接带入，导致部分源文件单独编译时报错。
#include <driver/gpio.h>

// ============================================================================
// 流浪地球 550W (MOSS) 板型引脚配置
// ----------------------------------------------------------------------------
// 证据来源（双重交叉验证）：
//   1) 官方原理图 SCH_550W_2025-09-08.pdf（moss_assets/schematics/）
//   2) V2.1 固件 Ghidra 反编译（550W固件V2.1完整反编译报告.md）
//      - FUN_4201d838(5,3,4) 直接证实 HC595: DS=GPIO5, SHCP=GPIO3, STCP=GPIO4
//      - FUN_4201dbe8 stopMotor 循环 4 次 gpio_set_level 印证四相电机
//
// 关于 V1.0 vs V3.0：
//   原理图是 V1.0（立创开发板 LCKFB-ESP32S3R8N8，插件），
//   V3.0 改为贴片模组 ESP32-S3-WROOM-1-N16R8（16MB Flash + 8MB PSRAM），
//   GPIO 逻辑延续，但务必以 V3.0 的 InteractiveBOM 最终核对。
// ============================================================================

// ---------- 主控规格 ----------
// ESP32-S3-WROOM-1-N16R8: 16MB Flash, 8MB PSRAM (config.json 中 target=esp32s3)

// ---------- I2C 总线 ----------
// 挂 SSD1306 OLED 与 OV2640 的 SCCB；R3/R5 1kΩ 上拉至 3V3
#define ESP550W_I2C_SCL_PIN       GPIO_NUM_1
#define ESP550W_I2C_SDA_PIN       GPIO_NUM_2
#define ESP550W_I2C_FREQ_HZ       400000

// ---------- OLED 显示屏 ----------
// U1 = HS96L03W2C03, 0.96 寸 I2C OLED, 地址 0x3C, 128x64
#define DISPLAY_SDA_PIN           ESP550W_I2C_SDA_PIN
#define DISPLAY_SCL_PIN           ESP550W_I2C_SCL_PIN
#define DISPLAY_WIDTH             128
#define DISPLAY_HEIGHT            64
#define DISPLAY_MIRROR_X          false
#define DISPLAY_MIRROR_Y          false
#define OLED_SSD1306_128X64       1   // 供 Kconfig/CMake 条件判断

// ---------- 步进电机（74HC595D -> 双 ULN2003 -> 双 24BYJ48）----------
// 3 根 GPIO 经串转并驱动 8 路输出；反编译 FUN_4201d838(5,3,4) 已证实
#define HC595_DS_PIN              GPIO_NUM_5    // SER 串行数据
#define HC595_SHCP_PIN            GPIO_NUM_3    // SCK 移位时钟
#define HC595_STCP_PIN            GPIO_NUM_4    // RCK 锁存时钟
// 注：HC595 的 OE 接 GND（常使能）、MR 接高（禁用清空），无需 MCU 控制

// ---------- WS2812 灯链（两组独立）----------
// 颗数三方证据一致（2026-12-17 反编译裁决）：
//   原厂固件 FUN_42020f90 → FUN_4201b53c(0x30, 2, 0)：GPIO48 只驱动 2 颗（4020 红灯组）；
//   官方 V3.0 BOM：FMLED4/5 = WS2812B-4020 ×2、FMLED1/2/3 = WS2812B-2020 ×3（V3.0 新增）；
//   V1.0 原理图：WS2812_4020 ×2（GPIO48）+ WS2812_1313 ×3（GPIO7）。
// 注意：V2.1 原厂固件未驱动 GPIO7 组（V3.0 硬件新增），本骨架按硬件实际颗数补齐灯效。
#define WS2812_MAIN_PIN           GPIO_NUM_48   // 4020 组（天眼红灯，原厂固件即此组）
#define WS2812_MAIN_COUNT         2
#define WS2812_SUB_PIN            GPIO_NUM_7    // 2020 组（V1.0 为 1313，BOM FMLED1-3）
#define WS2812_SUB_COUNT          3
#define BUILTIN_LED_PIN           GPIO_NUM_48   // 框架 GetLed() 用

// ---------- I2S 音频（全双工，无外置 codec）----------
// 输出: SPK_LCK/BCK/DOUT -> NS4168 (V3.0) / MAX98357 (V1.0)
// 输入: INMP441 数字麦克风 SCK/DIN/WS
#define AUDIO_INPUT_SAMPLE_RATE   24000
#define AUDIO_OUTPUT_SAMPLE_RATE  24000
#define AUDIO_I2S_SPK_GPIO_BCLK   GPIO_NUM_10   // SPK_BCK
#define AUDIO_I2S_SPK_GPIO_LRCK   GPIO_NUM_9    // SPK_LCK (WS)
#define AUDIO_I2S_SPK_GPIO_DOUT   GPIO_NUM_11   // SPK_DOUT
#define AUDIO_I2S_MIC_GPIO_SCK    GPIO_NUM_12   // MIC_SCK
#define AUDIO_I2S_MIC_GPIO_WS     GPIO_NUM_14   // MIC_WS
#define AUDIO_I2S_MIC_GPIO_DIN    GPIO_NUM_13   // MIC_DIN
// 无 ES8311 等 codec，走框架的 NoAudioCodecSimplex（I2S 直连）
#define AUDIO_I2S_METHOD_SIMPLEX  1

// ---------- 电池电量检测（ADC1-CH7，刻意避开与 WiFi 冲突的 ADC2）----------
// VBAT -> 100k/100k 分压 -> GPIO8；3.0-4.2V 降到 1.5-2.1V
#define VBAT_ADC_PIN              GPIO_NUM_8
#define VBAT_ADC_CHANNEL          ADC_CHANNEL_7  // ADC1_CH7
#define VBAT_DIVIDER_RATIO        2.0f           // 100k/100k
#define BATTERY_ADC_CALIBRATION   1.0f           // 按实测校准系数调整

// ---------- OV2640 摄像头（DVP 8 位并口）----------
#define CAM_PIN_D0                GPIO_NUM_42
#define CAM_PIN_D1                GPIO_NUM_45
#define CAM_PIN_D2                GPIO_NUM_46
#define CAM_PIN_D3                GPIO_NUM_41
#define CAM_PIN_D4                GPIO_NUM_18
#define CAM_PIN_D5                GPIO_NUM_16
#define CAM_PIN_D6                GPIO_NUM_17
#define CAM_PIN_D7                GPIO_NUM_40
#define CAM_PIN_XCLK              GPIO_NUM_21
#define CAM_PIN_PCLK              GPIO_NUM_15
#define CAM_PIN_VSYNC             GPIO_NUM_38
#define CAM_PIN_HREF              GPIO_NUM_39
#define CAM_PIN_PWDN              GPIO_NUM_47
#define CAM_PIN_RESET             GPIO_NUM_NC   // 视实际焊接，部分版本接其它脚
#define CAM_PIN_SCCB_SDA          ESP550W_I2C_SDA_PIN
#define CAM_PIN_SCCB_SCL          ESP550W_I2C_SCL_PIN
#define CAM_XCLK_FREQ_HZ          20000000
#define CAM_JPEG_QUALITY          12            // 1-63, 越小质量越高（识物/快照基准质量）
#define CAM_JPEG_QUALITY_STREAM   16            // 天眼推流用质量：降带宽、提帧率，VGA 下肉眼几乎无差

// ---------- 按键 ----------
// 注意：BOOT 按键在原理图未明确标注，GPIO0 是 ESP32-S3 常见 strapping 脚，
// 复刻时请按实板核对。触摸/音量键为可选项，默认留空。
#define BOOT_BUTTON_GPIO          GPIO_NUM_0
// #define TOUCH_BUTTON_GPIO      GPIO_NUM_NC   // 如无触摸键，注释掉
// #define VOLUME_UP_BUTTON_GPIO  GPIO_NUM_NC
// #define VOLUME_DOWN_BUTTON_GPIO GPIO_NUM_NC

// ---------- 板型标识（必须与 config.json 的 type 一致）----------
#define ESP550W_BOARD_TYPE        "esp-550w"

// ---------- 版本信息 ----------
// 集中定义，供 OTA 工具、Web 后台等统一引用，避免多处硬编码不一致。
// FW_VERSION：本复刻固件版本的回退值。权威来源是镜像 esp_app_desc（构建时由
// release_build.ps1 写入 CONFIG_APP_PROJECT_VER），运行期优先读描述符
// （见 mcp_local_ota.cc 的 RunningVersion()）；此处仅在描述符异常时兜底。
// 每次发布请与 release_build.ps1 的 -FwVersion 保持一致。
// HW_VERSION：对应硬件板型 V3.0（ESP32-S3-WROOM-1-N16R8）。
#ifndef FW_VERSION
#define FW_VERSION                "3.1.0"
#endif
#define ESP550W_HW_VERSION        "V3.0"

// ---------- 本地 OTA 自定义通道（与官方云端 OTA 隔离）----------
// 通道标识随 /Now、/status 与上传校验一起使用；客户端（ota_helper.py）必须匹配
// OTA_CHANNEL_NAME 且固件工程名必须等于 OTA_PROJECT_NAME，避免与官方板型 OTA 混用。
#define OTA_CHANNEL_NAME          "esp-550w-local"
#define OTA_PROJECT_NAME          "MOSS-550W"
#define OTA_DEFAULT_PORT          80
#define OTA_FALLBACK_PORT         8080

// ---------- Web 管理后台默认口令（首次启动时写入 NVS，可用 /api/password 修改）----------
#define ADMIN_DEFAULT_PASSWORD    "moss-550w"

// ---------- 人形追踪（本地 YOLO 行人检测 + 卡尔曼跟踪 + PID 云台）----------
// 依赖 esp-dl 的 pedestrian_detect 组件（pico_s8_v1_s3 模型，435KB，S3 单帧约 113ms）。
// 追踪默认关闭，避免占用摄像头/CPU；通过 Web 后台或 MCP 工具开启。
#define TRACK_DEFAULT_ENABLED       false      // 开机是否自动开启追踪
#define TRACK_INTERVAL_MS           150        // 检测周期（含解码+推理+后处理，≥130ms）
#define TRACK_SCORE_THRESHOLD       0.55f      // 行人置信度阈值（官方默认 0.7，此处略放宽以便追踪）
#define TRACK_TARGET_CLS            0          // pedestrian 模型只有一个类别，索引 0
// ---- 卡尔曼/跟踪参数 ----
#define TRACK_ASSOC_MAX_DIST        0.35f      // 目标关联最大归一化距离（超过则判为新目标）
#define TRACK_MISS_MAX              5          // 连续丢失多少帧后删除轨迹（出口缓冲区）
#define TRACK_KF_PROCESS_NOISE      0.08f      // 卡尔曼过程噪声（越大越相信观测，响应快）
#define TRACK_KF_MEAS_NOISE         0.15f      // 卡尔曼测量噪声（越大越相信预测，更平滑）
// ---- 闭环 PID 云台参数 ----
// 误差：目标框中心相对画面中心的归一化偏移（[-0.5,0.5]）→ 乘视场角得"视线角误差(度)"。
// 控制量：角速度指令（度/秒），再乘帧周期 dt 得单帧角度增量，叠加到电机反馈角度上。
// 参数单位：Kp [1/s]、Ki [1/s²]、Kd [s]；默认值经整定：半屏误差≈32° → 约 48°/s。
#define TRACK_CAM_FOV_H_DEG         65.0f      // OV2640 镜头水平视场（度）
#define TRACK_CAM_FOV_V_DEG         49.0f      // 垂直视场（度，4:3 画幅）
#define TRACK_PID_KP                1.50f      // 比例：每度视线误差对应的角速度
#define TRACK_PID_KI                0.15f      // 积分：消除静态偏差（步进电机低速摩擦）
#define TRACK_PID_KD                0.12f      // 微分：对误差变化率阻尼，抑制过冲
#define TRACK_PID_DEADZONE          0.05f      // 死区：中心 ±5% 画面内不动作，防抖
#define TRACK_PID_D_FILTER_TAU      0.08f      // 微分一阶低通时间常数（秒），抑制检测抖动
#define TRACK_PID_RATE_MAX          90.0f      // 角速度指令上限（度/秒），防猛甩
#define TRACK_PID_OUT_MAX           12.0f      // 单帧角度增量上限（度），防大跨度跳变
#define TRACK_PID_MIN_STEP_DEG      0.25f      // 小于该增量的输出不驱动电机（1 拍≈0.088°）
#define TRACK_PID_I_MAX             8.0f       // 积分限幅（度·秒），防积分饱和
#define TRACK_PAN_LIMIT_DEG         120.0f     // 水平软限位：相对追踪起点的最大转角（±度）
#define TRACK_TILT_LIMIT_DEG        45.0f      // 垂直软限位：相对追踪起点的最大转角（±度）
#define TRACK_PAN_SIGN              1          // 水平电机正方向是否对应画面向右（1/-1）
#define TRACK_TILT_SIGN             1          // 垂直电机正方向是否对应画面向下（1/-1）
#define TRACK_TILT_ENABLED          true       // 是否启用垂直轴跟随（可在后台/MCP 切换）
#define TRACK_FRAME_W              640        // 输入画面宽（VGA），用于中心归一化
#define TRACK_FRAME_H              480        // 输入画面高（VGA）

#endif // ESP_550W_CONFIG_H
