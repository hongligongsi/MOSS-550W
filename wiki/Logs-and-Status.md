# 日志与设备状态查询

本文整理 MOSS 550W 后台的两类可观测性能力：**日志**（发生了什么的历史事件）与 **`/api/status`**（此刻的实时状态快照）。两者互补，配合起来才能完整判断设备健康度。

> 本文字段以 `firmware_skeleton/main/boards/esp-550w/admin_server.cc` 与 `runtime_log.cc` 的当前实现（v3.2.0）为准；[REST API 参考](REST-API) 提供全接口索引。

## 1. 访问前提

后台监听 `http://<设备IP>:8080`，受三层保护：

1. **仅局域网白名单**（`net_lan.h`）：来源 IP 必须是 RFC1918 私有地址或回环地址；IPv6 双栈下 `::ffff:x.x.x.x` 映射地址会还原为点分十进制再判定；
2. **口令登录**：默认密码 `moss-550w`，`POST /api/login` 获取 token；
3. **写操作额外要求**：`X-Auth-Token` + `X-Requested-With`（CSRF 校验），且不能处于只读模式。

命令行取 token 示例（替换为实际设备 IP）：

```bash
curl -s -X POST http://192.168.31.74:8080/api/login \
  -H 'Content-Type: application/json' -d '{"password":"moss-550w"}'
# 返回 {"ok":true,"token":"..."}
curl -s http://192.168.31.74:8080/api/status \
  -H 'X-Auth-Token: <上一步的 token>'
```

后台页面「运行日志」视图（`data-view="logs"`）已封装上述流程，浏览器登录后可直接使用。

---

## 2. 日志：历史事件

后台「运行日志」页涉及三块独立缓冲，各 64 条、仅在内存中、重启即清空：

| 区块 | 接口 | 内容 |
|---|---|---|
| 设备运行日志 CONSOLE | `GET` / `DELETE /api/runtime-log` | 捕获的 `esp_log` 串口输出，即设备真实运行日志 |
| 操作与调用日志 AUDIT | `GET /api/logs` | 后台管理操作记录 + MCP 工具调用记录 |

### 2.1 运行日志 CONSOLE

**采集原理**：`RuntimeLogInit()` 在后台 `Start()` 时调用一次，通过 `esp_log_set_vprintf`（ESP-IDF v6 位于 `esp_log_write.h`）安装钩子。钩子把格式化后的行写入 64 条环形缓冲，并**转发给原回调**，所以串口输出不受影响。钩子是全局的，除 550W 板级模块外，上游小智框架的 WiFi/配网/IP/语音/网络日志也会一并捕获。

**每条字段**：

| 字段 | 含义 |
|---|---|
| `seq` | 全局自增序号，供前端增量轮询；`DELETE` 清空后不回退 |
| `t` | 开机至今毫秒数（非墙上时间，设备无 RTC 场景） |
| `lvl` | 数字级别：`0=V 1=D 2=I 3=W 4=E`，未知首字符归 `I(2)` |
| `tag` | 模块标签，从 `I (1234) tag: msg` 中解析 |
| `msg` | 原始完整格式行，单条上限 192 字节，超出截断 |

**查询参数**（均可选）：

| 参数 | 说明 |
|---|---|
| `since` | 只返回 `seq` 大于该值的条目（增量轮询，默认 0 返回全部） |
| `limit` | 最多返回条数（默认不限，前端每 2 秒取 200 条） |
| `level` | 最低级别 `0=V 1=D 2=I 3=W 4=E`（默认不过滤） |

响应示例：

```json
{
  "ok": true,
  "entries": [
    {"seq": 128, "t": 45320, "lvl": 2, "tag": "admin_server",
     "msg": "I (45320) admin_server: Admin server started on port 8080"}
  ],
  "count": 64, "latest": 128
}
```

`DELETE /api/runtime-log` 清空缓冲（只读模式拒绝），返回 `{"ok":true,"message":"runtime log cleared"}`；面板上的「清空」按钮即调用它，只影响显示缓冲，不影响设备运行。

**边界**：仅能回溯后台启动之后的日志，更早的上电/启动日志必须用串口查看；不落盘，重启丢失。

### 2.2 操作与调用日志 AUDIT

由 `GET /api/logs` 返回，手动刷新，含两个数组：

- `logs`（后台操作）：字段 `t`（开机毫秒）、`ip`（来源 IP）、`action`、`detail`、`ok`。`action` 包括 `ota_upload`、`ota_rollback`、`wakeword`、`track`、`led/red`、`motor`、`motor/stop`、`skyeye`、`reboot`、`factory_reset`、`logout`、`security`、`camera`、`time`、`display`。
- `mcp`（MCP 工具调用）：字段 `t`、`tool`（如 `self.LocalOTA.start`）、`detail`、`ok`、`ms`（耗时毫秒）。

### 2.3 日志实际包含哪些数据

按模块归类，便于判断哪些信息可在日志中查到：

| 类别 | 典型内容 |
|---|---|
| 后台与网络 | 后台端口、mDNS 状态、启动/停止、HTTP 错误码；上游框架的 WiFi 连接、拿到 IP、SNTP 对时 |
| 硬件配置 | 板型与 marker、WS2812 灯珠数、I2C 引脚、OLED 128×64/方向/息屏、摄像头分辨率/fps/画质、电池 mV 与电量%（Debug 级，默认日志级别下通常不输出） |
| 交互事件 | 唤醒词命中、云台角度、天眼流地址、人形追踪启停、LED/电机动作 |
| 摄像头与 AI | JPEG 字节数、base64 长度、HTTP 状态码、`Explain: answer=` 的完整 AI 回答文本、人形检测阈值 |
| MQTT / 智能家居 | 连接 URI、client_id、主题、HA 发现实体数、命令主题与前 80 字节 payload |
| OTA | 会话大小、目标版本与分区、写入进度百分比/字节数、校验与回滚结果 |
| 激活与授权 | 激活状态、序列号 `serial=`、MAC 地址、挑战失败响应体、限制模式看门狗触发 |
| 异常 | `NVS open failed`、外设初始化失败、错误码 `0x%x`、HTTP 状态码 |

**隐私边界**：不含管理密码明文、登录 token、WiFi 密码、音频流与图片原始字节（只记大小与回答文本）。但 `Explain: answer=` 的 AI 回答、MQTT 命令前 80 字节、序列号与 MAC 会出现在日志中；`board_probe.py` 导出的 `board_report.txt` 是明文，对外分享前先检查。

**注意**：403 拒绝（来源 IP 非局域网、未登录、只读模式）只返回 HTTP 响应体，**不写 `esp_log`**，因此运行日志里看不到被拒的记录；排查 403 请直接看响应体。

### 2.4 用日志判断设备状态：关键词速查

| 想判断 | 关键字 / 日志行 | 解读 |
|---|---|---|
| 后台就绪 | `Admin server started on port 8080` | 可访问 `:8080` |
| 后台异常 | `Admin server unavailable (0x…)` / `Admin server stopped` | 后台不可用，但 `voice features unaffected` 表示语音仍正常 |
| 启动完整 | `Board config OK` → `I2C bus ready` → `SSD1306 … ready` → `OV2640 init OK` → `Registering 550W-specific MCP tools` | 按顺序出现说明初始化链走完 |
| 屏幕降级 | `SSD1306 init failed, fallback to NoDisplay` | OLED 未识别，已降级无屏 |
| 摄像头异常 | `Camera init failed` / `Capture failed` / `GetJpegFrame failed` | 抓图链路故障 |
| 视觉 AI | `PedestrianDetect ready` / `Tracking task started` / `exited` | 检测与追踪任务运行状态 |
| 唤醒链路 | `Wake word '…' detected` | 语音唤醒到云台联动曾触发 |
| 云连接 | `MQTT connected to …` / `MQTT disconnected, auto reconnect in 5s` / `MQTT disabled or broker empty` | 云端连接状态 |
| OTA 全链 | `OTA session started` → `ota progress: …%` → `OTA complete: … restarting` → `OTA image confirmed valid, rollback cancelled` | 升级成功且回滚已取消 |
| 授权受限 | `activation state: activated=…, trial=…, restricted=…` / `ACTIVATION WATCHDOG TRIGGERED: restricted mode ON` | 是否被锁在试用限制模式 |
| 卡死检测 | 最新条目的 `seq` 与 `t` | 隔数秒不再增长，说明卡死或已静默 |

面板操作建议：先切「警告+」筛查 `E`/`W`，再切「全部」确认末尾是否为就绪信号；怀疑卡死时观察 `seq` 是否推进。

---

## 3. `/api/status` 实时状态

`GET /api/status` 返回当前瞬时值，是后台「概览」页 HUD 仪表的数据源。字段可能随版本增加，客户端应忽略未知字段。

### 3.1 顶层字段

| 字段 | 类型 | 说明 |
|---|---|---|
| `ok` | bool | 请求成功标志 |
| `device_state` | int | 设备状态枚举，见 3.2 |
| `voice_detected` | bool | 是否检测到语音 |
| `ip` | string | 当前 STA IP 地址 |
| `board` | string | 板型标识 `ESP550W_BOARD_TYPE` |
| `action_owner` | string | 当前持有独占动作的模块（空=无）；用于判断摄像头/云台是否被占用 |
| `camera` | object | 摄像头配置（由 `CameraConfig::ToJson()` 提供） |
| `skyeye` | bool | 天眼推流是否运行 |
| `skyeye_clients` | int | 天眼当前连接客户端数 |
| `skyeye_url` | string | 天眼流地址（含 `/stream`） |
| `skyeye_preset` / `skyeye_preset_key` / `skyeye_preset_label` | int / string / string | 天眼清晰度档位（0 极速 / 1 流畅 / 2 跟随同档 / 3 高清 / 4 超清）、键名与中文名（v3.2.0） |
| `skyeye_effective_fps` / `skyeye_frame_interval_ms` | int | 当前有效帧率与帧间隔；无人观看时为 0 / 停采（v3.2.0） |
| `av_on` | bool | 屏幕 + 灯光总开关状态（NVS `moss_sw/av_on`，v3.2.0） |
| `display` | object | `oled` / `orientation`（0 竖屏、1 横屏、2 竖屏翻转、3 横屏翻转）/ `orientation_name` / `orientation_label` / `portrait` / `screen_on` / `idle_timeout_sec` / `master_on`（v3.2.0） |
| `face_follow` | object | 人脸跟随状态：`running` / `client_connected` / `addr` / `port` / `has_face` / `missed_frames` / `params{...}`（v3.2.0） |

### 3.2 `device_state` 枚举（上游 `device_state.h`）

| 值 | 名称 | 含义 |
|---|---|---|
| 0 | `kDeviceStateUnknown` | 未知 |
| 1 | `kDeviceStateStarting` | 启动中 |
| 2 | `kDeviceStateWifiConfiguring` | 配网中 |
| 3 | `kDeviceStateIdle` | 空闲待唤醒 |
| 4 | `kDeviceStateConnecting` | 连接云端中 |
| 5 | `kDeviceStateListening` | 聆听中 |
| 6 | `kDeviceStateSpeaking` | 播报中 |
| 7 | `kDeviceStateNotifying` | 通知中 |
| 8 | `kDeviceStateUpgrading` | 升级中 |
| 9 | `kDeviceStateActivating` | 激活中 |
| 10 | `kDeviceStateAudioTesting` | 音频测试中 |
| 11 | `kDeviceStateFatalError` | 致命错误 |

### 3.3 嵌套对象

| 对象 | 字段 | 说明 |
|---|---|---|
| `battery` | `level` / `mv` / `charging` / `discharging` | 电量百分比、电压 mV、充/放电标志；≤15% 判 critical、16–30% low；3S 锂电 <10.5V 标红、<11.4V 标黄 |
| `motor` | `horizontal` / `vertical` / `busy` / `horizontal_busy` / `vertical_busy` / `rpm` / `align_threshold_deg` | 云台双轴角度、忙状态、转速与双轴对准停转阈值（v3.2.0） |
| `led` | `red_breath_level` / `brightness` / `effect` / `overlay` / `color` / `period_ms` | 主灯链状态；`red_breath_level` 1=红灯呼吸、2=红灯常亮 |
| `led`（副链） | `sub_override` / `sub_effect` / `sub_color` / `sub_period_ms` / `sub_brightness` | `sub_override=false` 时 `sub_effect="mirror"`，跟随主链相位 |
| `version` | `firmware` / `hardware` / `hardware_detected` / `board_marker` / `idf` / `board` | 固件版本、硬件版本与批次标记、ESP-IDF 版本 |
| `system` | `chip` / `cores` / `chip_revision` / `flash_mb` / `psram` / `heap_free_kb` / `heap_total_kb` / `heap_min_kb` / `psram_free_kb` / `uptime` / `wifi_rssi` | 芯片、内存（KB）、运行时长、WiFi 信号；未连 STA 时 `wifi_rssi=0` |

响应示例（节选）：

```json
{
  "ok": true, "device_state": 3, "voice_detected": false,
  "ip": "192.168.31.74", "board": "esp-550w", "action_owner": "",
  "battery": {"level": 87, "charging": false, "discharging": true, "mv": 12100},
  "motor": {"horizontal": 90, "vertical": 45, "busy": false,
            "horizontal_busy": false, "vertical_busy": false, "rpm": 12},
  "skyeye": false, "skyeye_clients": 0,
  "skyeye_preset": 2, "skyeye_preset_key": "follow", "skyeye_preset_label": "跟随同档",
  "skyeye_effective_fps": 0, "skyeye_frame_interval_ms": 0, "av_on": true,
  "display": {"oled": true, "orientation": 1, "orientation_name": "landscape",
              "orientation_label": "横屏", "portrait": false, "screen_on": true,
              "idle_timeout_sec": 60, "master_on": true},
  "face_follow": {"running": false, "client_connected": false, "addr": "moss-follow.local:18180"},
  "version": {"firmware": "3.2.0", "idf": "v6.1.1"},
  "system": {"chip": "ESP32-S3", "cores": 2, "flash_mb": 16, "psram": true,
             "heap_free_kb": 180, "uptime": "0d 2h 15m 8s", "wifi_rssi": -27}
}
```

---

## 4. 两者配合的排查流程

| 现象 | 先看 | 再看 | 判断 |
|---|---|---|---|
| 后台打不开 / 403 | HTTP 响应体（`source IP not allowed` / `unauthorized`） | 来源 IP、是否走代理或 TUN | 403 不进日志；先修网络路径或登录 |
| 页面能开但无数据 | `/api/status` 是否 200 | 运行日志有无 `Admin server started` | 服务是否真的就绪 |
| 设备疑似掉线 / 卡死 | `ping` 与 `/api/status` 的 `system.uptime` | 运行日志末尾 `seq`/`t` 是否推进 | 不推进即卡死或已断电 |
| WiFi 信号差 | `/api/status` 的 `system.wifi_rssi` | 运行日志中的断连/重连事件 | 结合 RSSI 与重连频率判断 |
| 某外设不工作 | `/api/status` 的 `camera` / `motor` / `action_owner` | 运行日志的 `E`/`W` 与初始化行 | 区分配置问题、硬件失败、动作被占用 |
| OTA 后异常 | `/api/status` 的 `version.firmware` 与 `device_state` | 运行日志的 OTA 全链与 `ACTIVATION WATCHDOG` | 确认版本、回滚与限制模式 |

## 5. 本机一键抓取

项目根目录提供 `board_probe.py`（双击 `查看后台数据.bat` 即可运行）：登录设备后依次读取只读接口，生成 `board_report.txt`。v3.1.1 起包含 `/api/runtime-log?limit=64`，并在报告末尾追加易读文本视图：

```text
# 128 [     45320ms] L2 admin_server: I (45320) admin_server: Admin server started on port 8080
```

报告为明文，含运行日志中的 AI 回答、MQTT 载荷片段、序列号等，分享前请注意脱敏。
