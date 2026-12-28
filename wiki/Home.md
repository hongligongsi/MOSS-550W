# MOSS 550W Wiki

欢迎来到 MOSS 550W 复刻固件骨架 Wiki。这里记录如何搭建、编译、调试和扩展 `esp-550w` 板型。

## 这个项目是什么

本项目基于小智 AI 开源框架 `xiaozhi-esp32`，是对原作者 `zk272761180` 发布的「流浪地球 550W（MOSS）小智 AI 生态中枢 V3.0」硬件项目的**学习性二次开发与复刻实现**——依据公开硬件资料与固件行为独立编写板型骨架，包含：

- ESP32-S3 板级初始化；
- 74HC595 双轴步进电机驱动；
- 双灯链 WS2812 灯效状态机；
- OV2640 摄像头基础接口；
- ADC1 电池电量检测；
- 35 个 550W 专有 MCP 工具注册（+ 4 个框架内置共 39 个，含人脸跟随、屏幕+灯光总开关、天眼五档清晰度、对准阈值）；
- 带口令鉴权的设备端 Web 管理后台；
- 本地 OTA 网页托管（校验、进度、回滚、独立通道）；
- 自定义唤醒词（默认 MOSS，可后台运行时修改）；
- NVS 角度记忆与状态管理。

## 这个项目不是什么

- 不是 MOSS 官方固件源码，也不代表原硬件项目作者；
- 不包含官方原理图、PCB、Gerber、固件或反编译产物；
- 不包含 MOSS 云端人格；
- 不提供激活码破解、密钥提取或授权绕过；
- 不是开箱即用的量产产品。

## 推荐阅读顺序

1. [快速上手](Quick-Start)
2. [构建与烧录](Build-and-Flash)
3. [硬件与 GPIO](Hardware-and-GPIO) / [硬件颜色标注说明](Hardware-Color-Guide)
4. [固件架构](Firmware-Architecture)
5. [Web 管理后台](Web-Admin)
6. [日志与设备状态查询](Logs-and-Status)
7. [天眼 MJPEG 推流](SkyEye-Streaming)
8. [人脸跟随](Face-Follow)
9. [MCP 工具](MCP-Tools)
10. [多端联动与服务生态](Ecosystem)
11. [发布说明与版本下载](Release-Notes)
12. [官方内测更新说明（存档）](Official-Update-Notes)

## 最新版本下载

预编译固件包与源码包已发布在 GitHub Releases：

**[v3.2.0-moss 发布页](https://github.com/hongligongsi/MOSS-550W/releases/tag/v3.2.0-moss)**（2026-12-28，最新）

- `MOSS-550W-v3.2.0-moss-*.zip`（以 Release 页面实际附件为准）：可烧录固件包，含 5 个 bin、`manifest.json`（地址 + SHA256）、`FLASH.txt`，以及带本地固件缓存的网页烧录器 `web_flasher/`（解压双击 `start_flasher.bat` 即可浏览器直烧）；
- `MOSS-550W-v3.2.0-moss-source-*.zip`：源码包（不含构建产物与逆向工具目录）。

v3.2.0 已按官方内测更新说明补齐 7 项能力：人脸跟随（PC 端 `moss-follow.local:18180` 回传坐标，设备端闭环）、天眼五档清晰度、OLED 四向竖屏布局、屏幕+灯光总开关、电机浮点增量/±90° 限位/平滑启停/复位修复/对准停转、图传推流稳定性修复。详见 [发布说明](Release-Notes) 与 [人脸跟随](Face-Follow)。

此前版本 [v3.1.2-moss](https://github.com/hongligongsi/MOSS-550W/releases/tag/v3.1.2-moss)、[v3.1.1-moss](https://github.com/hongligongsi/MOSS-550W/releases/tag/v3.1.1-moss)、[v3.1-moss](https://github.com/hongligongsi/MOSS-550W/releases/tag/v3.1-moss)、[v3.0-moss](https://github.com/hongligongsi/MOSS-550W/releases/tag/v3.0-moss) 保留在 Releases 页面。不想自己编译可直接下载固件包，按包内 `FLASH.txt` 烧录。变更清单见 [发布说明](Release-Notes)。

> 原作者同期发布的官方内测固件更新说明（人脸跟随、OLED 竖屏、OTA 内测流程等）见 [官方内测更新说明（存档）](Official-Update-Notes)，含与本复刻骨架的能力对照。

## 系统分层

```text
小智云端：人格、ASR/TTS、对话、激活、OTA
                 |
        WebSocket + JSON-RPC
                 |
本地终端：ESP32-S3 + esp-550w 板型
  - 音频与 OLED
  - 双轴步进电机
  - 双灯链 WS2812
  - OV2640
  - 电量检测
  - MCP 工具
  - Web 管理后台 :8080
```

## 当前完成度

| 能力 | 状态 |
|---|---|
| 板型骨架 | 完成 |
| 电机驱动 | 完成 |
| 灯效状态机 | 完成 |
| Web 后台 | 完成 |
| MCP 工具 | 完成（35 专有 + 4 内置 = 39） |
| 摄像头参数与视觉解释 | 完成（OV2640 探测待真机排查） |
| 天眼 MJPEG 推流 | 完成（五档清晰度、开启即弹观看页、推流稳定性修复），待真机验证 |
| 人脸跟随 | 完成（TCP 18180 闭环 PID、参数可保存、丢脸缓停），待真机验证 |
| OLED 四向竖屏 | 完成（竖屏状态栏/对话滚动/待机 Logo），待真机验证 |
| 屏幕 + 灯光总开关 | 完成（NVS 持久化，只控本机），待真机验证 |
| 电机控制增强 | 完成（浮点增量、±90° 限位、平滑启停、对准停转、复位修复、空档期保持力矩），待真机验证 |
| 本地 OTA 网页托管 | 完成，待真机验证 |
| HUD 仪表（电量 / Wi-Fi 雷达 / 双轴罗盘 / 运行·内存） | 完成 |
| 恢复出厂设置 | 完成（白名单清 NVS，保留配网与云端绑定） |
| 激活服务端交互 | 客户端骨架 |
| ESP-IDF v6.1.1 完整构建 | ✅ 通过，已发布 v3.2.0-moss 固件包 |
| 真机验证 | v3.1-moss 已在 N16R8 板烧录并配网成功（后台 :8080、IP 192.168.31.74）；v3.2.0 已编译发布但设备当前离线，尚未真机烧录（OLED/摄像头未焊，后台业务字段需浏览器登录核对） |

## 许可

原创代码采用 MIT。第三方资产不随仓库分发，详见 [第三方资产说明](https://github.com/hongligongsi/MOSS-550W/blob/main/THIRD_PARTY_NOTICES.md)。
