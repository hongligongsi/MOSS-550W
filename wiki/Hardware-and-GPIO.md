# 硬件与 GPIO

本页汇总 `esp-550w` 板型的引脚分配。所有常量以 [`config.h`](https://github.com/hongligongsi/MOSS-550W/blob/main/firmware_skeleton/main/boards/esp-550w/config.h) 为唯一来源。

> V1.0 与 V3.0 在模组和封装上存在差异。下表按当前骨架配置整理，实际焊接后必须用万用表和 InteractiveBOM 再核对一次。

## 主控

| 项目 | 配置 |
|---|---|
| 芯片 | ESP32-S3 |
| 模组 | ESP32-S3-WROOM-1-N16R8 |
| Flash | 16MB |
| PSRAM | 8MB |
| 目标 | `esp32s3` |

## I2C 与 OLED

| 信号 | GPIO |
|---|---:|
| SDA | 1 |
| SCL | 2 |
| 频率 | 400kHz |
| OLED 地址 | 0x3C |
| 分辨率 | 128×64 |

OLED 与 OV2640 SCCB 共用 I2C 总线。

## 步进电机

| 信号 | GPIO | 说明 |
|---|---:|---|
| HC595 DS | 5 | 串行数据 |
| HC595 SHCP | 3 | 移位时钟 |
| HC595 STCP | 4 | 锁存时钟 |

信号路径：

```text
ESP32-S3 -> 74HC595D -> ULN2003 -> 24BYJ48
```

74HC595 的 OE 接地、MR 接高，因此不需要额外 MCU 控制。

**角度与唤醒姿态规则：**

- **开机默认 0 度**：每次上电 `StepperMotor` 不恢复断电前角度，`current_angle_` 固定为 `{0, 0}`（`reset_base_`、`wake_angle_`、`rpm` 仍从 NVS 恢复）；
- **唤醒转到唤醒姿态**：唤醒词命中时，板级 `OnWakeWordDetected` 调 `StepperMotor::RotateToWakeAngle()`，转到通过 `self.motion.save_current_as_wake`（MCP）保存的 `wake_angle_`；
- 若从未保存过唤醒姿态，`wake_angle_` 默认 `{0, 0}`，唤醒时停在 0 度不动作；电机正忙（追踪/手动旋转中）则跳过本次；
- 对应上游框架补丁见 `firmware_skeleton/patches/wake-angle.patch`（新增 `Board::OnWakeWordDetected` 虚回调）。

## WS2812

| 灯链 | GPIO | 数量 |
|---|---:|---:|
| 主灯链 | 48 | 4 |
| 子灯链 | 7 | 2 |

V3.0 实际灯珠数量与物理排布需按实板确认。

## I2S 音频

| 方向 | 信号 | GPIO |
|---|---|---:|
| 扬声器 | BCLK | 10 |
| 扬声器 | LRCK / WS | 9 |
| 扬声器 | DOUT | 11 |
| 麦克风 | SCK | 12 |
| 麦克风 | WS | 14 |
| 麦克风 | DIN | 13 |

采样率：24kHz。无外置音频 Codec，使用 I2S 直连方案。

## 电池检测

| 项目 | 配置 |
|---|---|
| GPIO | 8 |
| ADC | ADC1-CH7 |
| 分压 | 100k / 100k |
| 分压比 | 2.0 |
| 标称电池范围 | 3.0–4.2V |

ESP32-S3 的 ADC2 与 WiFi 存在冲突，因此电池检测使用 ADC1。

## OV2640

| 信号 | GPIO |
|---|---:|
| D0 | 42 |
| D1 | 45 |
| D2 | 46 |
| D3 | 41 |
| D4 | 18 |
| D5 | 16 |
| D6 | 17 |
| D7 | 40 |
| XCLK | 21 |
| PCLK | 15 |
| VSYNC | 38 |
| HREF | 39 |
| PWDN | 47 |
| RESET | 视实际版本 |
| SCCB SDA | 2 |
| SCCB SCL | 1 |

XCLK 频率：20MHz。JPEG 质量参数越小质量越高。

## 按键

| 信号 | GPIO | 说明 |
|---|---:|---|
| BOOT | 0 | 常见 strapping 引脚，按实板核对 |

触摸键和音量键为可选功能，当前默认不启用。

## 上电前检查

1. 电源极性与电压是否正确；
2. 3.3V 和 GND 是否连通；
3. 电机外部供电是否足够；
4. 共地是否可靠；
5. I2C 上拉是否存在；
6. ADC 分压电阻是否正确；
7. WS2812 数据方向和电平是否兼容；
8. 摄像头排线方向是否正确；
9. 是否存在 GPIO 复用冲突；
10. 首次上电是否使用限流电源。

## 修改引脚的安全流程

1. 先确认硬件版本；
2. 查原理图和 InteractiveBOM；
3. 用万用表复测；
4. 只修改 `config.h`；
5. 重新编译并串口观察；
6. 小电流、低转速测试；
7. 记录到 Wiki。
