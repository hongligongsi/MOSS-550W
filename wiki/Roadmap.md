# 路线图

本页列出 MOSS 550W 骨架的后续改进方向。优先级为建议值，可根据实际复刻进度调整。

## 第一阶段：构建与真机基线

- [x] 在 ESP-IDF v6.0.1+ 完成完整编译；（ESP-IDF v6.1.1，`D:\Espressif`；已烧录真机 COM3 实测启动，见 `34ff39f`）
- [x] 核对 V3.0 实板所有 GPIO；（27 信号对照原理图 + 反编译 `FUN_4201d838(5,3,4)` + 真机日志三方一致：I2C 1/2、HC595 3/4/5、WS2812 7/48、VBAT 8、SPK 9/10/11、MIC 12/13/14、CAM 15/21/38/39/47 + D0-D7 42/45/46/41/18/16/17/40）
- [ ] 验证 OLED 显示；（✅ 驱动初始化验证通过：无降级日志、`MossOledDisplay` 正常输出；显示方向与画面效果待人眼确认）
- [ ] 验证 I2S 麦克风与扬声器；（✅ 通道初始化验证通过：`Simplex channels created` / `Audio codec started` / 重采样 16k→24k；收发音质待人耳/对话测试）
- [ ] 验证 ADC 电量读数；（✅ 引脚与分压核对通过：GPIO8=ADC1-CH7，3.0~4.2V→1.5~2.1V 与分压比 2.0 一致；`BATTERY_ADC_CALIBRATION=1.0` 精度待万用表对照）
- [ ] 验证电机方向和相序；（✅ 引脚 (5,3,4) 与 24BYJ48 标准八拍相序核对通过；「-1 向右/向下」方向语义待真机旋转确认）
- [x] 核对 WS2812 数量与排布；（已由反编译裁决：原厂固件唯一灯带初始化 `FUN_42020f90 → FUN_4201b53c(0x30,2,0)` 证实 GPIO48 只有 2 颗（4020 红灯组 FMLED4/5），GPIO7 组 3 颗（2020 FMLED1-3，BOM 标注 V3.0 新增、V2.1 固件未驱动）；三方证据一致为 2+3=5 颗，`config.h` 已修正 `WS2812_MAIN_COUNT 4→2`、`WS2812_SUB_COUNT 2→3`）

## 第二阶段：摄像头与天眼

- [ ] 完成 OV2640 稳定性测试；（需真机验证）
- [x] 补全视觉解释接口；（`camera_ov2640.cc::Explain()` 云端 POST + Base64 + 响应兼容）
- [x] 实现 MJPEG HTTP 推流；
- [x] 增加 JPEG 快照；
- [x] 完善天眼状态机；
- [x] 实现红灯隐私提示；
- [x] 增加可配置的分辨率、帧率和质量；（`camera_config.h/.cc`、`camera_limits.h`、NVS 持久化、`/api/camera`、`GET/POST /api/camera`）
- [ ] 完成真机稳定性验证。（需真机验证）

## 第三阶段：OTA 与恢复

- [x] 实现本地 OTA 网页托管；
- [x] 增加固件上传校验；（魔数 0xE9 + app_desc 魔数 + 可选整包 SHA256）
- [x] 增加版本与大小校验；（`ota_logic.h`：版本比较、分区容量校验，同版本/降级需 `X-OTA-Force: 1`）
- [x] 增加升级进度显示；（`/status` 返回 `ota_written/ota_total/ota_percent`，上传页轮询展示）
- [x] 增加升级失败回滚；（失败路径 `esp_ota_abort`、`/rollback`、`self.LocalOTA.rollback`、开机 `LocalOtaConfirmBoot()`）
- [x] 明确自定义 OTA 通道；（`OTA_CHANNEL_NAME="esp-550w-local"`，随 `/Now`/`/status`/上传响应返回）
- [x] 避免与官方板型 OTA 混用。（工程名必须为 `MOSS-550W`，`/Now` 返回 `channel` 与 `board`）

## 第四阶段：Web 后台安全

- [x] 增加管理员口令；（默认 `moss-550w`，加盐 SHA256 存 NVS，`POST /api/password` 修改）
- [x] 增加会话 token；（`X-Auth-Token` 或 `moss_token` HttpOnly Cookie，30 分钟滑动过期）
- [x] 增加 CSRF 防护；（所有写操作要求 `X-Requested-With: MOSS-Admin`）
- [x] 增加来源 IP 限制；（`lan_only` 默认开启，仅 RFC1918/回环来源，可 NVS 配置）
- [x] 增加操作日志；（`GET /api/logs`，后台操作 32 条 + MCP 调用 32 条）
- [x] 增加配置导入导出；（`GET /api/config/export`、`POST /api/config/import`）
- [x] 提供只读模式。（`POST /api/security {"read_only":true}`，写操作 403）

## 第五阶段：MCP 工具完善

- [x] 补全所有占位回调；（`mcp_tools` 下无「骨架占位」，静态检查兜底）
- [x] 增加工具参数边界测试；（`tests/test_mcp_bounds.py` 静态边界回归 + `tests/test_logic.cpp`）
- [x] 增加错误码；（`mcp_tools/mcp_error.h`，统一 `[E_XXX]` 前缀）
- [x] 增加动作互斥；（`action_guard.h/.cc`，天眼/本地 OTA 串行独占）
- [x] 增加电机占用状态；（`IsAxisBusy()`、`self.motion.get_status`、`/api/status` 双轴忙闲字段）
- [x] 增加工具调用日志；（`mcp_log.h/.cc` 32 条环形缓冲，经 `/api/logs` 查看）
- [x] 增加姿态预设管理。（`SavePreset/ApplyPreset/ListPresetsJson/DeletePreset` + 4 个 MCP 工具）

## 第六阶段：工程质量

- [x] 增加单元测试；（`tests/test_logic.cpp` + `tests/run_host_tests.ps1`，5 组 40+ 断言）
- [x] 增加静态分析；（`.clang-tidy` + CI `static-analysis` 任务）
- [x] 增加编译警告门禁；（`tools/check_warnings.py` 拦截板型目录警告）
- [x] 增加 CI；（`.github/workflows/ci.yml`：主机测试 / 静态分析 / ESP 构建，首次运行 `host-tests` 与 `static-analysis` 通过）
- [x] 增加硬件版本检测；（`board_info.h/.cc`：eFuse BLOCK3 + NVS 批次标记，`/api/status` 暴露）
- [x] 增加配置文件校验；（`tools/validate_config_json.py` + `config_validate.h` 运行时校验）
- [x] 增加多上游版本兼容说明。（`wiki/Upstream-Compatibility.md`）

## 第七阶段：时间、显示与集成（V3.1 扩展）

- [x] SNTP 时间兜底与后台时区设置；（`time_sync.h/.cc`：IP 获取后启动 lwIP SNTP，默认 `ntp.aliyun.com` 每小时重同步，作为小智云端 `server_time` 的兜底；`GET/POST /api/time` 改时区/NTP/自动开关并可立即校准，配置存 NVS；配合 `patches/time-sync.patch` 统一 UTC+POSIX TZ 模型）
- [x] 后台屏幕方向与熄屏调整；（`moss_oled_display.h/.cc`：方向 0/180°/左右镜像/上下镜像 + 无操作熄屏秒数，立即生效并掉电保存；`GET/POST /api/display`，管理页含方向分段控件与熄屏滑杆，0=常亮）
- [x] MQTT 与 Home Assistant Discovery；（`moss_mqtt.h/.cc`：esp-mqtt 独立 worker 任务串行收发，自动重连 5s；连接后向 `<prefix>/<component>/<node>_<object>/config` 发布 retained 发现配置，HA 自动出现设备「MOSS 550W」下 16 个实体：双灯链 light、追踪/天眼/红灯 switch、云台 pan/tilt number、电量/电压/RSSI/温度/内存/运行时间 sensor、锁定 binary_sensor、重启/回中 button；状态 5s 上报 + 变化即时上报；`GET/POST /api/mqtt` 配置 Broker/账号/ClientID/Discovery 前缀）
- [x] 美化配网界面（MOSS 550W 品牌化）；（`wifi_configuration.html` 换 MOSS 550W 品牌皮肤：与后台/OTA 同一套 HUD 设计令牌、品牌头图与中英双语标题；配网热点名改为 `MOSS-550W-XXXX`，默认时区 UTC+8，见 `patches/wifi-ap-ssid.patch` + `Esp550wBoard::GetSsidPrefix()`）

## 第八阶段：HUD 仪表与设备维护（V3.0-moss，已完成）

- [x] 三套界面（后台 / OTA / 配网）统一 MOSS 550W 科幻 HUD 风；（深空黑 + 天眼红 + 荧光青，四角括号 / 细网格 / 径向光晕）
- [x] 电量圆形仪表盘；（SVG 环 + 48 格刻度，取 `battery.level / charging / mv`，后端无电流字段故不显示瓦数）
- [x] Wi-Fi 信号雷达扫描；（`system.wifi_rssi` dBm 驱动，同心网格 + 旋转扫描扇 + 强度弧，分级着色）
- [x] 云台双轴刻度罗盘；（`motor.horizontal / vertical` 浮点度驱动，水平 360° / 垂直 ±90°）
- [x] 运行时间 / 堆内存双环；（`system.uptime` + `heap_free_kb / heap_total_kb`，后端补真实总量字段）
- [x] 后台卡片重排；（天眼置顶 → 设备状态 → 系统与版本 → 识别 → 控制 → 视觉与系统 → 系统维护）
- [x] 天眼开启即弹观看页；（同步抢占弹窗上下文 + 自动弹窗开关，偏好存 localStorage）
- [x] 恢复出厂设置；（`POST /api/factory/reset`，白名单清 7 个 MOSS NVS 命名空间，保留配网/云端绑定/出厂信息/运动密码，输入 `FACTORY` 双重确认）
- [x] IDF v6.1.1 编译通过并发布 v3.0-moss 固件包 / 源码包；（`release_build.ps1` 一键打包，GitHub Releases 发布）

## 实施记录

| 日期 | 变更 | 问题与说明 |
|---|---|---|
| 2026-12-16 | 摄像头参数可配置（分辨率/帧率/画质） | 帧率由推流速率的帧间隔实现（OV2640 无直接 fps 寄存器）；推流停止后恢复识物基准质量 `CAM_JPEG_QUALITY` |
| 2026-12-16 | 本地 OTA 全面加固 | 上传前先读取 288 字节镜像头做校验，失败时不擦写分区；`esp_ota_set_boot_partition` 补齐；`/rollback` 依赖 bootloader `APP_ROLLBACK_ENABLE` |
| 2026-12-16 | Web 后台鉴权 | 管理页改为登录后携带 `X-Auth-Token`；默认口令首次启动写入 NVS 并在日志告警；取来源 IP 用 `httpd_req_to_sockfd`+`getpeername`（取不到时按放行处理避免误杀） |
| 2026-12-16 | MCP 工具完善 | 预设应用按绝对角度差换算步数并同时启动双轴定时器；`ActionGuard` 互斥天眼与 OTA；所有关键失败带 `[E_XXX]` 前缀 |
| 2026-12-16 | 工程质量 | 主机测试用 PlatformIO 自带 MinGW g++（GCC 5.1，`-std=c++14`）；CI 的 `esp32-build` 因上游频繁变动暂为信息性任务 |
| 2026-12-16 | 远程提交与 CI | 主分支提交 `675a38d`（阶段 2–6 代码/文档/测试）；`d687cae` 补齐 `.github/workflows/ci.yml`；GitHub Actions 运行 `49835528713` 整体成功（`host-tests` 11s、`static-analysis` 20s、`esp32-build` 信息性任务） |
| 2026-12-17 | MCP 工具全面优化 | 新增 `mcp_logic.h` 统一参数校验/确认词/冷却器；修复 `rotate_both` 双轴启动与 `save_current_as_wake` 仅存水平轴问题；新增 `self.motion.stop` / `go_to_reset`；全工具统一 `WithHint` 错误引导与结构化日志（`ok`/`ms`）；天眼记录具体失败原因并防抖；OTA 启动自动关天眼；新增集成契约测试并接入 CI |
| 2026-12-16 | 灯效控制完善 | `/api/led` 支持 `auto` 恢复设备状态灯效、全局亮度（仅传 brightness 不切效果）、`period`/`period_ms` 兼容与参数校验；`/api/status` 回显当前灯效状态；Web 后台新增自动/亮度控件与状态回显；`ClearOverlay()` 保留天眼红灯优先级 |
| 2026-12-17 | SNTP/时区、屏幕调节、MQTT/HA、配网品牌化 | 提交 `dd11654`（`time_sync` + `/api/time`、OLED 方向/熄屏 + `/api/display`、`moss_mqtt` 16 实体 HA Discovery + `/api/mqtt`）、`fe04015`（OLED 表情动画优化）、`9245111`（配网热点 `MOSS-550W-XXXX`）；时区模型统一为 UTC + POSIX TZ，`ota.cc` 不再手工偏移 |
| 2026-12-17 | 真机首启崩溃修复 | 提交 `34ff39f`：①板级构造提前 `esp_netif_init`/事件循环，修复 `tcpip_send_msg_wait_sem` 断言；②httpd 控制端口冲突（32768 留给配网组件，32769~32771 分给后台/天眼/OTA），修复配网页 abort；真机 COM3 实测启动至配网模式稳定运行 |
| 2026-12-17 | 真机硬件项核对（GPIO/串口日志） | 27 信号 GPIO 全部与原理图/反编译一致；OLED、I2S、HC595 初始化通过。发现：①OV2640 探测失败 `0x106 ESP_ERR_NOT_SUPPORTED`（排线/供电 LDO_CE/SCCB 待查，影响天眼）；②IDF v6 下 mDNS 不可用，`moss-admin.local` 解析失败需用 IP 访问；③WS2812 数量冲突（固件 4+2=6 vs BOM 3+2=5）待裁决 |
| 2026-12-17 | WS2812 数量反编译裁决并修正 | 反编译全量检索：原厂唯一灯带初始化 `FUN_4201b53c(0x30,2,0)` → GPIO48×2（4020 红灯 FMLED4/5）；GPIO7×3（2020 FMLED1-3）为 V3.0 新增、V2.1 固件未驱动。`config.h` 修正为 2+3=5 颗（原 4+2=6），ws2812_led 注释同步；主机测试全过 |
| 2026-12-18 | 后台 HUD 化与设备维护 | 三套界面统一 MOSS 科幻风；新增电量环 / Wi-Fi 雷达 / 双轴罗盘 / 运行·内存双环；天眼置顶与自动弹窗；恢复出厂（白名单清 NVS）。静态验证发现 RSSI 负 dBm 判断 bug 并修复；后端补 `heap_total_kb` 真实字段 |
| 2026-12-18 | 编译与发布 | IDF v6.1.1 编译通过（`xiaozhi.bin` 4,481,504 B，app 余 28%）。**编译期发现** `nvs_erase_namespace` 在 IDF v6 不存在，改 `nvs_erase_all` 修复（`f23e817`）。一键发布脚本 `release_build.ps1` + 源码打包脚本，产出固件包 4.59MB / 源码包 23.3MB；打 `v3.0-moss` 标签发布到 GitHub Releases（`aca0137`） |

## 未完成项（阻塞原因）

- **第一阶段感官验证项**：GPIO 全量、OLED/I2S/ADC/电机引脚与初始化已核对通过；剩余需人工确认：
  OLED 显示方向与画面、扬声器/麦克风音质、ADC 精度（万用表对照）、电机方向语义、WS2812 数量点灯裁决。
- **OV2640 探测失败（真机）**：`Camera probe failed with error 0x106`，摄像头未识别——检查排线、
  视觉板 LDO_CE 供电、SCCB 共用 I2C；修复后才能做天眼/追踪/稳定性测试。
- **IDF v6 下 mDNS 不可用**：`moss-admin.local` 无法解析，后台暂用 IP 访问；待上游 mdns 组件适配。
- **OV2640 稳定性测试 / 真机长时间稳定性验证**：需实物板连续运行观察（摄像头推流、MQTT 重连、NVS 写入寿命等）。
- **v3.1-moss 已在 N16R8 真机烧录验证（2026-12-20）**：全片擦除后烧录 5 个产物校验通过，启动日志确认工程名 `MOSS-550W` / 版本 `3.1.0`、后台 `:8080` 启动、热点 `MOSS-550W-7141`、配网成功（设备 IP `192.168.31.74`，RSSI -27）。OLED（SSD1306）与 OV2640 报错为测试板未焊这两块，非固件问题；HUD 仪表 / 弹窗 / 恢复出厂等后台字段需浏览器登录后台核对（沙箱代理导致 LAN-only 403，工具进程读不到，已提供本机 `查看后台数据.bat`）。现网 V2.1 固件无 OTA 旁路，升级到 3.1.0 前必须先有线烧一次。

## 非目标

以下内容不属于本仓库路线图：

- 恢复官方量产固件源码；
- 提取或绕过官方激活；
- 恢复云端 MOSS 人格；
- 公开分发受限官方资料；
- 声称与官方 IP 或硬件作者存在合作。
