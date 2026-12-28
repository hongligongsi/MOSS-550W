# MOSS 550W · 小智 AI 复刻固件骨架

![MOSS 550W V3.0 小智 AI 智能中枢](assets/moss-550w-v30.jpg)

> 上图为原硬件项目 V3.0 官方宣传图，版权归原作者 `zk272761180` 及相应权利人所有，仅用于说明本项目所复刻的硬件对象，不受本项目 MIT 许可覆盖。

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/Platform-ESP32--S3-000000.svg)](https://www.espressif.com/en/products/socs/esp32-s3)
[![Framework](https://img.shields.io/badge/Framework-xiaozhi--esp32-2ea44f.svg)](https://github.com/78/xiaozhi-esp32)
[![Docs](https://img.shields.io/badge/Wiki-Home-orange.svg)](wiki/Home.md)

> 面向「流浪地球 550W（MOSS）」硬件的 `esp-550w` 板型学习骨架：步进电机云台、双灯链 WS2812、OV2640 摄像头、电量检测、35 个专有 MCP 工具（人脸跟随、天眼五档清晰度、OLED 四向竖屏、屏幕+灯光总开关等），以及带鉴权的设备端 Web 管理后台。
>
> **项目来源**：本项目是基于 [流浪地球 550W（MOSS）小智 AI 生态中枢 V3.0](https://oshwhub.com/zk272761180/v30-wandering-earth-moss550w-xia)（原作者 `zk272761180`）的**学习性二次开发与复刻实现**。固件代码依据公开的硬件原理图、BOM 以及对 V2.1 固件的互操作性分析独立重写，用于个人技术学习与复刻研究。
>
> **本项目不是 MOSS 官方固件源码，也不是官方项目。** 云端 MOSS 人格、激活服务与官方量产固件不在本仓库范围内。

---

## 项目状态

| 模块 | 状态 | 说明 |
|---|---|---|
| `esp-550w` 板型骨架 | 已完成 | 基于小智上游 `Board` / `WifiBoard` 接口 |
| 74HC595 双轴步进电机 | 已实现 | 八拍相序、异步步进、NVS 角度记忆 |
| 双灯链 WS2812 状态机 | 已实现 | 7 种灯效、三层优先级、天眼红灯联动 |
| OV2640 摄像头 | 已实现 | 初始化、抓帧、镜像与翻转；分辨率/帧率/画质可配置；`Explain()` 云端视觉解释已补全 |
| 设备端 Web 后台 | 已实现 | `:8080` REST API、口令登录与安全控制、状态面板、灯效、云台、天眼、摄像头配置、日志、配置导入导出 |
| MCP 工具 | 已实现 | 35 个专有工具 + 4 个框架内置工具（统一错误码与引导、动作互斥、结构化日志、姿态预设、按轴并发、人脸跟随、屏幕+灯光总开关） |
| 天眼 MJPEG 推流 | 已实现 | `:80` 视频流、快照、状态 JSON、最多 2 个客户端；五档清晰度（极速/流畅/跟随同档/高清/超清）随时切换，推流启动时序与断连重连增强 |
| 人脸跟随 | 已实现 | TCP 18180（`moss-follow.local:18180`），PC 端回传归一化人脸坐标，设备端 PID 闭环驱动云台；参数可调可保存，丢脸 4~10 帧缓停，与天眼/人形追踪互斥 |
| 人形追踪 | 已实现 | 本地 YOLO 行人检测 + 卡尔曼跟踪 + 闭环 PID 云台（实际角度反馈、双轴跟随、软限位、抗积分饱和），不联网、约 6fps |
| 时间与屏幕 | 已实现 | 联网 SNTP 自动校时（默认 `ntp.aliyun.com`，后台可改时区/NTP/手动校准并持久化）；OLED 四档方向（竖屏 / 横屏 / 竖屏翻转 180° / 横屏翻转 180°，竖屏含状态栏、对话滚动与待机 Logo）与无操作熄屏时长后台可调、掉电保存；屏幕+灯光总开关一键关闭本机 OLED 与全部灯链且重启保持；MOSS 表情动画全面升级（抗锯齿眼睛 + 眨眼状态机 + 视线/眉毛平滑插值 + 各状态微动作，黑白 1bpp 用 Bayer 抖动做灰阶层次） |
| Home Assistant | 已实现 | 内置 MQTT 客户端 + Home Assistant MQTT Discovery（16 个实体：主/副灯链、云台角度、追踪/天眼/红灯、电量/电压/RSSI/温度/内存/运行时间、目标锁定、重启/回中按钮），后台填 Broker 即自动发现 |
| 本地 OTA 网页托管 | 已实现 | 镜像头/工程名/版本/大小/SHA256 校验、升级进度、失败回滚、独立 OTA 通道 |
| 激活服务端交互 | 仅客户端骨架 | 不包含 challenge 伪造、密钥提取或授权绕过 |
| ESP-IDF 完整构建与真机验证 | 待验证 | 需在目标小智主工程和实际硬件上完成 |

> 代码按上游当前接口编写，但上游更新频繁。完整编译步骤见 [构建与烧录](wiki/Build-and-Flash.md)。

---

## 功能概览

### 1. 双轴步进电机云台

通过两片 74HC595D 扩展输出，驱动两组 ULN2003 + 24BYJ48 步进电机：

- 3 根 GPIO 控制 8 路四相输出；
- 支持水平轴、垂直轴和双轴运动；
- 支持角度、方向、转速和急停；
- 使用 `esp_timer` 异步步进，避免阻塞 MCP 协议线程；
- 角度记忆保存在 NVS。

关键接线由原理图与固件反编译互相印证：`DS=GPIO5`、`SHCP=GPIO3`、`STCP=GPIO4`。

### 2. 双灯链 WS2812 灯效状态机

- 主灯链：`GPIO48`，4 颗；
- 子灯链：`GPIO7`，2 颗；
- 7 种效果：关闭、常亮、闪烁、呼吸、彩虹、跑马、来回扫描；
- 50Hz 帧循环，统一计算颜色与亮度；
- 三层优先级：天眼红灯覆盖层、一次性瞬态层、设备状态层；
- 天眼启动时常亮、停止时渐灭，并恢复设备状态灯效。

### 3. 设备端 Web 管理后台

固件内置独立 HTTP 服务，避免与上游配网页面及原厂 `:80` OTA 页面冲突：

```text
http://moss-admin.local
http://<设备IP>:8080
```

支持设备状态、电量、灯效、云台姿态、天眼开关、实时预览、摄像头参数、安全设置、操作日志、固件手动 OTA 上传/URL 下载与回滚、重启。默认口令 `moss-550w`，首次启动应通过后台修改；接口清单见 [Web 管理后台](wiki/Web-Admin.md)。

### 4. 天眼 MJPEG 推流

天眼启动后，设备在 `:80` 提供独立视频服务：

```text
http://moss-admin.local/           # 简易观看页
http://moss-admin.local/stream     # MJPEG 视频流
http://moss-admin.local/snapshot   # 当前 JPEG 快照
http://moss-admin.local/status     # 推流状态 JSON
```

- OV2640 直出 JPEG，默认约 10fps；
- 使用 `multipart/x-mixed-replace` 标准 MJPEG 边界帧；
- 最多允许 2 个视频客户端；
- 启动成功点亮天眼红灯，停止或启动失败熄灭；
- Web 后台内嵌实时预览，也可打开独立直播页；
- 本地 OTA 启动前会自动停止天眼，释放端口和摄像头。

详细说明见 [天眼 MJPEG 推流](wiki/SkyEye-Streaming.md)。

### 5. 人形追踪

摄像头本地检测行人并驱动云台自动跟随,**完全不联网**:

- 三段闭环:YOLO 行人检测(esp-dl,435KB 模型)→ 卡尔曼跟踪 → PID 云台;
- 实测约 6fps,默认关闭,通过 Web 后台「🎯 人形追踪」或 `self.vision.track_person` 开启;
- 检测阈值、PID 参数、死区等可在 `config.h` 与后台调整。

详细说明见 [人形追踪](wiki/Person-Tracking.md)。

### 6. MCP 工具框架

按小智 `self.<模块>.<功能>` 命名规范注册工具：

| 分类 | 数量 | 示例 |
|---|---:|---|
| 姿态控制 | 15 | 旋转、停止/回零、查询角度、状态、姿态预设、对准停转阈值 |
| 天眼与视觉 | 6 | 启动、停止、状态、推流地址、人形追踪、五档清晰度 |
| 本地 OTA | 3 | 开启升级、关闭升级、回滚 |
| 激活管理 | 2 | 查询状态、提交激活码 |
| 其他 | 3 | 播报时间、口令校验、修改唤醒词 |
| 设备总开关与人脸跟随 | 6 | 屏幕+灯光总开关、人脸跟随启停/状态/参数/恢复默认 |
| 框架内置 | 4 | 音量、屏幕亮度、主题、拍照 |
| **合计** | **39** | 35 个专有工具 + 4 个框架内置工具 |

工具描述与参数面向大模型设计；失败统一返回 `[E_XXX]` 错误码，长时动作由 `ActionGuard` 互斥，调用记录进入 `/api/logs`。

---

## 与原版的区别

本项目是对 MOSS 550W V3.0 硬件项目的学习性二次开发复刻，与原厂量产固件定位不同，差异集中在以下三点：

| 对比项 | 原厂固件 | 本项目（复刻实现） |
|---|---|---|
| **激活码** | 需原厂激活码 / 授权服务，作者私有管理 | **无需激活码**：不依赖原厂激活机制，接入小智云端即可使用；不提供、不提取、不伪造任何授权信息 |
| **开发自由度** | 闭源二进制，不可读、不可改 | **更高**：MIT 开源、详细中文注释、可编译可烧录，板型与外设代码可自由二次开发 |
| **功能** | 原厂功能集 | **更多**：在原版硬件行为基础上新增设备端 Web 管理后台、天眼 MJPEG 推流、系统与版本监控、电脑直连真机调试等 |

需要说明的边界：

- "无需激活码"指本复刻实现不接入原厂授权校验；这不是破解，也没有绕过任何保护措施。
- MOSS 人格、提示词与对话逻辑在小智云端智能体中，取决于你自己的云端配置，不在固件内。
- 相同的部分（GPIO 映射、步进电机驱动、红灯逻辑、MCP 工具规模）依据原理图与固件互操作性分析对齐，见 [固件架构](wiki/Firmware-Architecture.md)。

---

## 快速开始

### 方式一：直接阅读文档

1. [Wiki 首页](wiki/Home.md)
2. [快速上手](wiki/Quick-Start.md)
3. [构建与烧录](wiki/Build-and-Flash.md)
4. [硬件与 GPIO](wiki/Hardware-and-GPIO.md)

### 方式二：接入小智主工程

```bash
# 1. 克隆小智框架
git clone https://github.com/78/xiaozhi-esp32.git
cd xiaozhi-esp32

# 2. 拷贝本仓库的板型目录到主工程
cp -r /path/to/MOSS-550W/firmware_skeleton/main/boards/esp-550w main/boards/

# 3. 按文档修改 Kconfig、CMakeLists 和组件依赖
#    详见 firmware_skeleton/INTEGRATION.md

# 4. 编译
python scripts/build.py esp-550w
```

前置条件：

- ESP-IDF `v6.0.1+`；
- ESP32-S3，建议 `N16R8`（16MB Flash + 8MB PSRAM）；
- 小智 `xiaozhi-esp32` 主工程；
- 如缺少组件，需补充 `esp32-camera`、`led_strip`。

> 本仓库提供的是板型目录，不是独立 ESP-IDF 工程。不要直接在本仓库根目录执行 `idf.py build`。

---

## 系统架构

```text
                       小智 AI 云端
             人格 / 对话 / ASR / TTS / 激活
                            |
                   WebSocket + JSON-RPC
                            |
+---------------------------+----------------------------+
|                                                    |
|                   ESP32-S3 本地终端                 |
|             xiaozhi-esp32 + esp-550w 板型            |
|                                                    |
|  音频输入输出   OLED   电机云台   WS2812   OV2640    |
|       |          |        |         |         |    |
|       +----------+--------+---------+---------+    |
|                            |                        |
|                    MCP 工具注册层（35）              |
|                            |                        |
|              Web 管理后台 :8080 / 天眼 :80          |
+----------------------------------------------------+
```

- **大脑在云端**：MOSS 人格提示词和对话逻辑由小智智能体提供。
- **终端在本地**：本仓库负责板级外设、设备状态和工具暴露。
- **后台在设备**：无需额外 App，可通过浏览器调试硬件。

---

## 目录导航

```text
.
├── README.md                         # GitHub 项目首页
├── LICENSE                           # 原创代码 MIT 协议
├── NOTICE                            # 第三方声明
├── THIRD_PARTY_NOTICES.md            # 许可边界
├── LICENSES/                         # 上游协议副本
├── wiki/                             # 项目 Wiki
│   ├── Home.md
│   ├── _Sidebar.md
│   ├── Quick-Start.md
│   ├── Build-and-Flash.md
│   ├── Hardware-and-GPIO.md
│   ├── Firmware-Architecture.md
│   ├── Web-Admin.md
│   ├── SkyEye-Streaming.md
│   ├── MCP-Tools.md
│   ├── FAQ.md
│   └── Roadmap.md
├── firmware_skeleton/
│   ├── README.md                     # 骨架模块详细说明
│   ├── INTEGRATION.md                # 主工程接入步骤
│   └── main/boards/esp-550w/         # 可拷贝的板型目录
├── 550W复刻完全攻略.md
├── 550W电路原理图分析.md
├── 550W固件V2.1逆向分析.md
├── 550W固件V2.1完整反编译报告.md
├── 550W官方资料包深度解析.md
├── 项目文件目录说明.md
└── index.html                        # 交互式复刻看板
```

---

## 关键设计

### 为什么电量检测使用 ADC1

`VBAT` 经 100k/100k 分压后接 `GPIO8 = ADC1-CH7`。ESP32-S3 的 ADC2 与 WiFi 存在使用冲突，因此不将电池采样放到 ADC2。

### 为什么电机只需要 3 根 GPIO

74HC595D 将串行数据转换为 8 路并行输出，再分别驱动两组四相步进电机。这样可以用 3 根信号线控制双轴云台。

### 为什么管理后台使用 8080 端口

上游配网服务和原厂本地 OTA 已使用 `:80`。本项目的管理后台使用独立 `:8080`，通过 `moss-admin.local` 访问；天眼视频服务在按需启动时使用 `:80`，两者通过端口分离。若 80 端口被配网服务占用，天眼启动会失败而不会进入假运行状态。

### 为什么没有 MOSS 人格源码

MOSS 的人格、提示词和对话策略配置在小智云端智能体中，不在 ESP32 固件内。复刻本地终端无法恢复云端账号数据，也不需要把云端人格写入固件。

---

## 文档入口

| 想了解什么 | 推荐阅读 |
|---|---|
| 第一次搭建 | [快速上手](wiki/Quick-Start.md) |
| 编译、烧录、排错 | [构建与烧录](wiki/Build-and-Flash.md) |
| 引脚与外设 | [硬件与 GPIO](wiki/Hardware-and-GPIO.md) |
| 固件模块如何协作 | [固件架构](wiki/Firmware-Architecture.md) |
| Web 后台与 API | [Web 管理后台](wiki/Web-Admin.md) |
| 天眼视频流 | [天眼 MJPEG 推流](wiki/SkyEye-Streaming.md) |
| 人脸跟随 | [人脸跟随](wiki/Face-Follow.md) |
| 39 个 MCP 工具 | [MCP 工具](wiki/MCP-Tools.md) |
| 官方内测更新与能力对照 | [官方内测更新说明](wiki/Official-Update-Notes.md) |
| 常见问题 | [FAQ](wiki/FAQ.md) |
| 后续开发计划 | [路线图](wiki/Roadmap.md) |
| 主工程接入细节 | [INTEGRATION.md](firmware_skeleton/INTEGRATION.md) |

---

## 开源声明

本项目是对原作者 `zk272761180` 发布的「流浪地球 550W（MOSS）小智 AI 生态中枢 V3.0」硬件项目的**学习性二次开发与复刻实现**。

流浪地球系列是国产科幻电影的登顶之作，也向世界展现了中华文化在科幻领域的独特表达。本项目源于对这一 IP 的喜爱，以及把正在学习的知识与小智 AI 生态深度结合的探索——我们希望借这个复刻项目，验证 ESP32-S3 在人工智能与复杂外设条件下的能力边界与稳定性，也验证小智 AI 生态在现阶段能够支撑的实用形态。

**开源目的仅为学习交流与弘扬流浪地球精神内核。** 我们尊重原作品版权，承诺不以此项目进行商业化盈利，同时反对将开源成果挪作商业盈利的行为。

### 本项目采用的协议

与上游原项目声明的 CC BY-NC-ND 3.0 不同，本仓库采用 **原创代码 MIT + 第三方资产隔离** 的发布方式：

- `firmware_skeleton/` 及原创说明文档采用 [MIT](LICENSE)，可自由学习、修改与再开发；
- 小智上游 `xiaozhi-esp32` 为 MIT，协议副本见 [LICENSES/MIT-xiaozhi-esp32.txt](LICENSES/MIT-xiaozhi-esp32.txt)；
- MOSS 官方原理图、PCB/Gerber、官方固件、反编译伪代码、官方宣传图和原始资料包**不在本仓库内**；
- 上述第三方资产不受本项目 MIT 覆盖，仍遵循其原有条款，具体见 [第三方资产说明](THIRD_PARTY_NOTICES.md)。

本项目仅参考原项目的公开硬件资料与固件行为，独立重写板型与外设代码，**不复制、不改写、不再分发**原项目受 CC BY-NC-ND 3.0 保护的原理图、PCB、固件及反编译产物；原项目的相关权利归原作者所有。

「流浪地球」「MOSS」及相关名称、角色和形象的权利归各自权利人所有。本项目不声称与官方 IP、原硬件作者、小智 AI 或乐鑫存在合作或背书关系。二手流转的硬件商品不在本项目支持范围内。

---

## 贡献

欢迎提交 Issue 和 Pull Request，尤其是：

- ESP-IDF / 小智上游版本适配；
- 编译错误与警告修复；
- 真机 GPIO、电机方向、灯珠数量的核对；
- Web 后台与 MCP 工具测试；
- 文档与翻译。

提交前请阅读 [贡献指南](CONTRIBUTING.md) 和 [第三方资产说明](THIRD_PARTY_NOTICES.md)。不要提交官方固件、原理图、Gerber、反编译伪代码或任何授权绕过内容。
