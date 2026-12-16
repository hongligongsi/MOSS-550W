# OLED MOSS 表情与信息界面

0.96 寸 SSD1306（128×64，I2C 0x3C）上运行自研 MOSS 界面，**不依赖 LVGL**：直接写 1bpp 页显存（1024 字节），10Hz 定时器渲染，像素无变化时不刷 I2C。

## 1. 界面布局

```text
┌──────────────────────────────────────────────┐  y=0
│ 12:34     36C                 [███ ] 87%     │  顶部信息栏：时间 / 温度 / 电量
├──────────────────────────────────────────────┤  y=10
│                                              │
│        ( ◉ )        ( ◉ )                    │  中间：MOSS 眼睛动画（随状态变表情）
│                                              │
├──────────────────────────────────────────────┤  y=52
│ 192.168.1.23                         IDLE    │  底部：IP 地址（左）+ 模式标签（右）
└──────────────────────────────────────────────┘  y=63
```

- **时间**：NTP 对时后 `HH:MM`（24 小时制）；未对时显示 `--:--`；
- **温度**：ESP32-S3 内置温度传感器（`Board::GetTemperature`），取整显示如 `36C`；读取失败显示 `--C`；
- **电量**：`PowerManager` ADC 采样，图标充填 + 百分比；无效显示 `--%`；
- **IP**：WiFi STA 当前 IPv4；未联网显示 `NO IP`；过长时自动截断避免压到右侧标签。

## 2. 表情状态

| 状态 | 触发条件 | 眼睛表现 | 底部标签 |
|---|---|---|---|
| 待机 `Idle` | 设备空闲 | 大圆眼 + 每 1.8s 左右/上下轻扫视 + 每 3.6s 眨眼 | `IDLE` |
| 监听 `Listening` | Listening / AudioTesting | 睁大眼（13~14px 呼吸）、瞳孔居中、两侧声波弧线 | `LISTEN` |
| 思考 `Thinking` | 启动/配网/连接/升级/激活 | 瞳孔向上 + 底部三颗转圈点 | `THINK` |
| 说话 `Speaking` | Speaking / Notifying | 瞳孔居中 + 底部 7 根声波口型柱起伏 | `TALK` |
| 追踪 `Tracking` | 人形追踪运行但未锁定 | 瞳孔左右持续扫视 | `TRACK` |
| 锁定 `Locked` | 追踪锁定目标 | 瞳孔按目标 `(cx,cy)` 偏移 + 四角取景框 | `LOCK` |
| 告警 `Alert` | 电量 ≤ 15% | 最大圆眼 + 小瞳孔 + 闪烁感叹号与边框 | `ALERT` |

优先级：`Alert > Locked > Tracking > 设备语音状态（Listening/Speaking/Thinking）> Idle`。

## 3. 自动熄屏与方向调整

- **无操作熄屏（默认 30 秒）**：仅在待机（`Idle`）状态计时；`last_activity_ms_` 由以下事件刷新：
  - 唤醒词/按键引起的设备状态变化（Listening/Speaking 等）；
  - 追踪启动/停止、目标出现/丢失；
  - 告警状态变化；
  - `SetStatus` / `ShowNotification` / `SetEmotion` / `SetChatMessage` / `ClearChatMessages` 等界面调用；
  - `SetPowerSaveMode(false)`。
- 框架每秒调用的 `UpdateStatusBar()` **不计入**用户操作，否则永远不会熄屏；
- 熄屏后任何上述事件到达即自动点亮并整屏重绘；
- 追踪运行、告警、对话过程中不会熄屏；`SetPowerSaveMode(true)` 会强制熄屏。
- **后台可调**（「视觉与系统 → OLED 屏幕」卡片或 `/api/display`）：
  - **显示方向**：`正常 / 180° 翻转 / 左右镜像 / 上下镜像`（对应 `esp_lcd_panel_mirror` 的 X/Y 开关；SSD1306 为 128×64 固定分辨率，不支持 90° 旋转），修改立即生效并整屏重刷；
  - **无操作熄屏**：滑块 `0~300` 秒，`0` 表示常亮，其余有效范围 `5..3600` 秒（也可直接调 API 设更大值）；
  - 两项设置保存在 NVS 命名空间 `moss_disp`（键 `orient` / `idle_sec`），掉电保持；出厂默认取 `config.h` 的 `DISPLAY_MIRROR_X/Y`（均 `false`）与 30 秒。

## 4. 资源与并发

- 显存：`uint8_t fb_[8][128]`（1KB，页格式 `fb[page][x]`，bit0 为页内顶部行），SSD1306 `draw_bitmap(0,0,128,64)` 一次发送；
- 渲染：`esp_timer` 10Hz，在 `ESP_TIMER_TASK` 上下文执行，内部 `std::mutex` 保护；所有 `Display` 虚接口只记活动时间/置脏标记，不阻塞调用线程；
- 脏帧检测：`memcmp(fb, last_fb)` 相同则跳过 I2C 刷新（静止待机几乎不占总线）；
- 5×7 ASCII 字体仅内置 `0-9 A-Z : . - % ! / 空格`，文本自动转大写，不显示中文。

## 5. 文件

| 文件 | 说明 |
|---|---|
| `main/boards/esp-550w/moss_oled_display.h/.cc` | MOSS OLED 界面实现（自绘帧缓冲、字体、眼睛动画、信息栏、30s 熄屏） |
| `main/boards/esp-550w/esp_550w_board.cc` | 用 `MossOledDisplay` 替代框架 `OledDisplay`；实现 `GetTemperature()` |
| `main/boards/esp-550w/esp_550w_board.h` | 声明 `GetTemperature()` 与显示初始化 |
