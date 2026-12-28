# MOSS 550W 固件发布说明

## v3.2.0-moss（2026-12-28）- **按官方内测更新说明补齐全部 7 项能力**（人脸跟随 / 天眼五档 / OLED 四向竖屏 / 屏幕+灯光总开关 / 电机平滑与限位 / 复位修复 / 推流稳定）

- **人脸跟随**：新增独立服务 `FaceFollow`（TCP 18180，`moss-follow.local:18180`）。PC 端逐行 JSON 回传归一化坐标 `{"x","y"}` / `{"valid":false}`，设备端用 `GimbalPid` 闭环驱动双轴云台；支持 `{"type":"config", ...}` 在线改参并保存 NVS（`moss_face`）、`{"type":"ping"}`/`pong`、预览帧（length-prefixed JPEG，1~10 fps）。Kp/Ki/Kd/死区/最大角速度/单帧最大转角/双轴软限位/丢脸帧数 4~10（默认 6，缓停）/预览帧率/`tilt`/`mirror` 全部可调，`reset_params` 恢复出厂；默认不开机执行、待机不跟随、与天眼/人形追踪互斥（`ActionGuard`）。协议见 [Face-Follow](Face-Follow)。
- **天眼五档清晰度**：`skyeye_presets.h` 定义 极速 / 流畅 / 跟随同档（随 `camera_config`）/ 高清 / 超清，`POST /api/skyeye {preset}`、`GET /api/skyeye`、MCP `self.SkyEye.set_quality`，保存 NVS `moss_cam/sky_preset`，观看页与后台可随时切换。
- **OLED 四向竖屏**：方向 0 竖屏 / 1 横屏 / 2 竖屏翻转 180° / 3 横屏翻转 180°（`display_logic::Orientation*`，默认横屏），竖屏含顶部状态栏、对话区自动滚动、待机 Logo 与 IP；NVS `moss_disp` 旧值自动迁移（`orient_ver=2`）。
- **屏幕 + 灯光总开关**：`DeviceSwitches`（NVS `moss_sw/av_on`）一键同时关闭/开启本机 OLED 与两条 WS2812 灯链，重启保持；只控本机，不影响智能家居灯。后台 `/api/display {master_on}` 与 MCP `self.device.set_av`。
- **电机控制增强**：浮点角度增量（`step_residual_` 累计不丢步）、垂直 ±90° 软限位、平滑启停（`RampStepsForTotal` / `RampStepIntervalUs`）、双轴对准后自动停转（阈值 0.05°~2.0°，默认 0.25°，`/api/motor {align_threshold_deg}` 与 MCP `self.motion.set_align_threshold`）、停止后 600 ms 空档期保持力矩、`GoToReset` 多级复位修复（非法角度先校准再重试）。
- **图传推流稳定性**：启动时序调整（先起服务再开采集）、无效连接自动回收计数、观看页指数退避重连、无人观看自动降速/停采（`/status` 返回有效帧率与帧间隔）。
- **后台与接口**：新增 `GET /api/motor`、`GET /api/skyeye`、`GET/POST /api/face-follow`；`/api/status` 补 `motor.align_threshold_deg`、`skyeye_preset*`、`skyeye_effective_fps`、`display{...}`、`av_on`、`face_follow{...}`；恢复出厂白名单增加 `moss_sw`、`moss_face`；后台页面新增五档分段控件、对准阈值滑块、四向方向按钮、总开关与人脸跟随卡片。
- **MCP 工具**：新增 8 个（`self.device.set_av`、`self.FaceFollow.start/stop/get_status/set_params/reset_params`、`self.motion.set_align_threshold`、`self.SkyEye.set_quality`），专有工具合计 35 个。
- **验证**：主机单测全部通过（新增 `TestMotorLogicExtended` / `TestSkyEyePresets` / `TestFaceFollowLogic` 及四向方向用例）；`idf.py build` 通过并核验镜像头 `project=MOSS-550W` / `version=3.2.0`；**产物** `xiaozhi.bin` = 0x45BD80（4,570,496 字节），app 分区剩余 27%。
- **发布包**：固件包 `MOSS-550W-v3.2.0-moss-*.zip`、源码包 `MOSS-550W-v3.2.0-moss-source-*.zip`，均含网页烧录器且固件缓存已同步为 3.2.0。

## v3.1.2-moss（2026-12-21）

- **修复后台「仅局域网」白名单误杀所有访问**（严重）：ESP-IDF 在 `CONFIG_LWIP_IPV6=y` 时 httpd 用 `PF_INET6` 建监听套接字，IPv4 客户端以 `::ffff:a.b.c.d` 映射形式出现；而 `GetPeerIp` 按 16 字节 `sockaddr_in` 硬解析 28 字节 `sockaddr_in6`，取到的是 `sin6_flowinfo`（恒为 0），来源 IP 被解析成 `0.0.0.0`，落在私有网段白名单之外，**导致包括本机在内的所有浏览器访问后台都被 403 `source IP not allowed (LAN only)`**。
- `GetPeerIp` 改用 `sockaddr_storage` 按 `ss_family` 分派：`AF_INET` 走原路径；`AF_INET6` 先识别 IPv4-mapped（前 10 字节为 0、第 10–11 字节为 `0xffff`）并还原点分十进制，其余原样 `inet_ntop` 出 IPv6 文本。缓冲区扩到 `INET6_ADDRSTRLEN`（46 字节）。
- `net_lan.h` 新增 `IsPrivateIpText`：IPv4 走原有 RFC1918/回环判定；IPv6 放行 `::1` 回环、`fe80::/10` 链路本地、`fc00::/7` 唯一本地、`::ffff:x.x.x.x` 映射（转交 IPv4 判定）。`AdminAuth::IsLanIp` 改委托该入口。主机单测补 14 项 IPv6/映射/非法文本用例。
- 版本号递增到 `3.1.2`，已烧录验证：`http://192.168.31.74:8080/` 返回 200（页面 92KB），`POST /api/login` 正常下发 token。
- **产物**：`xiaozhi.bin` = 4,522,240 字节，镜像头核验 `project=MOSS-550W` / `version=3.1.2`。
- **发布包**：固件包 `MOSS-550W-v3.1.2-moss-*.zip`、源码包 `MOSS-550W-v3.1.2-moss-source-*.zip`，均含网页烧录器且固件缓存已同步为 3.1.2。

## v3.1.1-moss（2026-12-20）

- **新增「运行日志」面板**：后台导航栏新增独立视图，远程查看设备 `esp_log` 串口输出。此前后台只有操作审计日志（`/api/logs`），看不到配网 IP、初始化等真实运行日志；现在通过 `esp_log_set_vprintf` 钩子旁路采集到 64 条环形缓冲，后台每 2 秒增量拉取，支持级别筛选（信息+/警告+/仅错误/全部）、暂停、清空、自动滚动。钩子把日志转发给原回调，串口输出不受影响。
- **新增 REST 接口**：`GET /api/runtime-log`（参数 `since`/`limit`/`level`，增量轮询）、`DELETE /api/runtime-log`（清空，只读模式拒绝）。详见 [REST-API](REST-API.md)。
- 审计日志（操作记录 + MCP 调用）同时补上前端展示，接在「运行日志」面板下半区，无需再手动调接口。
- 版本号递增到 `3.1.1`，便于 OTA 识别新版本。
- **产物**：`xiaozhi.bin` = 0x44FEA0（4,521,632 字节），app 分区剩余 27%；镜像头核验 `project=MOSS-550W` / `version=3.1.1`。
- **发布包**：固件包 `MOSS-550W-v3.1.1-moss-*.zip`、源码包 `MOSS-550W-v3.1.1-moss-source-*.zip`（`*` 为构建时 commit 哈希，以 Release 页面实际附件为准），均含网页烧录器且固件缓存已同步为 3.1.1。
- **修复发布脚本**：`release_build.ps1` 打包前先同步烧录器固件缓存，并在复制前清理旧的 `web_flasher/` 目录，避免同名 commit 重复打包残留旧固件或形成嵌套目录。

## 工作区变更：手动 OTA 与构建标识

- 手动 OTA 增加后台文件上传、设备端 HTTP URL 下载、进度/回滚状态与待确认版本回滚入口；上传页支持跨域推送并验证 SHA256。
- OTA 写入统一使用共享校验会话，校验 `MOSS-550W` 镜像名、版本和分区容量。
- `release_build.ps1` 默认使用 `MOSS-550W` 镜像名与 `3.1.0` 版本，可通过 `-FwVersion` 指定新版本。
- OTA 助手默认固件路径修正，并支持 SHA256 与强制同版/降级选项。
- 修复 `release_build.ps1` 镜像头校验：PowerShell 5.1 把 `0xABCD5432` 解析为负 Int32，与 `ToUInt32` 的正数永不相符，导致打包阶段误报「不是有效的 ESP 应用镜像」；改为十六进制字符串比对。

- **版本**：v3.1-moss（2026-12-20 构建，基于 v3.0-moss 的全部后续改动重新打包）
- **代码提交**：以 `806cc4f` 为基准（含 `e45a25d` 镜像工程名 `MOSS-550W` + 版本 `3.1.0` + `X-OTA-Force` 旁路、后台排版优化、主 Logo 与项目看板更新、网页烧录器）
- **编译环境**：ESP-IDF v6.1.1 / ESP32-S3 / 分区表 `partitions/v2/16m_550w.csv`
- **产物**：`xiaozhi.bin` = 0x449030（4,493,360 字节），app 分区剩余 28%；镜像头已核验 `project=MOSS-550W` / `version=3.1.0`
- **发布包**：固件包 `MOSS-550W-v3.1-moss-*.zip`、源码包 `MOSS-550W-v3.1-moss-source-*.zip`（文件名末尾为构建时的 commit 哈希，以 Release 页面实际附件为准），已作为 `v3.1-moss` Release 附件发布在本仓库 Releases 页面；本地生成目录 `releases/` 不入库
- **发布包内含网页烧录器**：固件包 zip 除 5 个 bin + `manifest.json` + `FLASH.txt` + 文档外，还带 `web_flasher/` 目录（页面、启动脚本、本地固件缓存）。解压后双击 `web_flasher/start_flasher.bat`，用 Chrome / Edge 打开 `localhost:8765` 即可浏览器直烧，无需安装 ESP-IDF 或 Python 版 esptool；`web_flasher/firmware/` 已缓存同版本 5 个 bin（SHA256 与顶层一致），离线也能载入固件（烧录引擎仍需首次联网从 CDN 加载）
- **本地 OTA**：`ota_host/update.json` 已同步指向 `MOSS-550W-3.1.0.bin`（SHA256 与包内一致）

## 本次发布包含

### 新增功能

- **恢复出厂设置**：后台「系统维护」卡新增按钮，需输入 `FACTORY` 二次确认；按白名单清空 7 个 MOSS 配置命名空间后自动重启。保留 Wi-Fi 配网、云端绑定、出厂信息与运动控制密码，口令回到 `moss-550w`。
- **天眼开启即弹大窗**：点「开启天眼」自动弹出设备端观看页；新增「开启时自动弹大窗」开关，偏好本地记忆。弹窗在点击同步栈中抢占，规避浏览器拦截。
- **三组 HUD 仪表**：Wi-Fi 信号雷达（扫描扇 + 强度弧）、云台双轴刻度罗盘、运行时间 / 堆内存双环表；后端补真实字段 `system.heap_total_kb`，不虚构数据。
- **电量圆形仪表盘**：SVG 环 + 48 格刻度，取 `battery.level / charging / mv` 真实值；后端无电流字段，故不显示瓦数。

### 界面与体验

- 后台卡片重排：**天眼置顶** → 设备状态 → 系统与版本 → 识别（唤醒词 / 人形追踪）→ 控制 → 视觉与系统 → 系统维护。
- 三套界面（后台 / OTA / 配网）统一 MOSS 550W 科幻 HUD 风：深空黑 + 天眼红 + 荧光青，四角括号、细网格、径向光晕。
- 补齐 Apple HIG 细节：44px 触控区、rem 动态字体、语义化标题；修复固定顶栏抖动、卡片等高与手机 / 电脑响应式布局。
- 配网热点改为 `MOSS-550W-XXXX`，默认时区 UTC+8，oTA 页同步换肤。

### 稳定性与底层

- 修复真机首启两处致命问题：板级构造函数提前初始化网络栈（消除 `Invalid mbox` 断言）、为多个 httpd 实例分配唯一控制端口（消除 `EADDRINUSE`）。
- SNTP 自动校时、OLED 表情与信息界面、闭环 PID 云台、双灯链独立控制、MultiNet 自定义唤醒词、MQTT / HA Discovery 均已纳入。

## 烧录产物

| 文件 | 烧录地址 | 说明 |
| --- | --- | --- |
| `bootloader.bin` | `0x0` | Bootloader |
| `partition-table.bin` | `0x8000` | 分区表（16m_550w.csv） |
| `ota_data_initial.bin` | `0xd000` | OTA 初始数据 |
| `xiaozhi.bin` | `0x20000` | 应用固件 |
| `generated_assets.bin` | `0xc00000` | 语音模型 + MOSS 唤醒词（**必须一起烧**） |

完整一键命令见包内 `FLASH.txt`，每个文件的 SHA256 见 `manifest.json`。首次烧录或改过分区表时先 `idf.py erase_flash`。

## 验证状态

- ✅ ESP-IDF v6.1.1 全量编译通过（`BUILD_EXIT=0`），生成上述 5 个产物。
- ✅ 前端静态检查通过：JS 语法、DOM id 引用、弹窗时序、NVS 白名单。
- ✅ 已在编译期发现并修复 `nvs_erase_namespace` API 不存在的问题（改用 `nvs_erase_all`）。
- ✅ **已在 N16R8 真机烧录验证**（2026-12-20）：全片擦除后烧录 5 个产物全部校验通过，串口日志确认工程名 `MOSS-550W` / 版本 `3.1.0`、后台 `:8080`、热点 `MOSS-550W-7141`；手机配网成功，设备 IP `192.168.31.74`（RSSI -27）。
- ⚠️ 后台业务字段（HUD 仪表 / 弹窗 / 恢复出厂等）需在浏览器登录后台核对：测试环境代理导致 LAN-only 403，工具进程读不到接口，已提供本机双击运行的 `查看后台数据.bat` 生成报告。测试板未焊 OLED 与摄像头，SSD1306 / OV2640 报错属硬件缺失、非固件问题。

## 已知限制

- 浏览器可能拦截自动弹窗（少数严格设置下）；被拦截时后台会提示改点「直播页」按钮。
- 恢复出厂**不会**清除 Wi-Fi 凭据与云端绑定；如需彻底重配网，请另行擦除对应 NVS 命名空间。
- 后台状态字段在本地静态预览时全为 `—`，这是没有设备后端 `/api/status` 所致；真机托管或填设备 IP 后正常显示。
- 电量仪表不显示瓦数：后端未采集电流，只上报电压与电量百分比。
