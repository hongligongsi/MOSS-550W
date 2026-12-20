# REST API 参考

Web 管理后台监听 `:8080`，所有控制接口使用 POST 和 JSON。

## 通用响应

成功：

```json
{
  "ok": true
}
```

失败：

```json
{
  "ok": false,
  "message": "错误说明"
}
```

## GET /

返回内嵌管理页面 HTML。

## GET /api/status

返回设备状态：

```json
{
  "ok": true,
  "state": "idle",
  "voice_detected": false,
  "ip": "192.168.1.100",
  "board": "esp-550w",
  "battery": {
    "level": 87,
    "charging": false,
    "discharging": true,
    "mv": 12100
  },
  "motor": {
    "horizontal": 90,
    "vertical": 45
  },
  "skyeye": false,
  "skyeye_clients": 0,
  "skyeye_url": "http://192.168.1.100/stream",
  "led": {
    "red_breath_level": 0,
    "brightness": 255,
    "effect": "auto",
    "overlay": false,
    "color": "#00ffff",
    "period_ms": 2400
  }
}
```

字段可能随版本增加，客户端应忽略未知字段。

其中 `battery` 对象字段（驱动后台「功耗电量圆形仪表盘」）：

| 字段 | 类型 | 说明 |
|---|---|---|
| `level` | int | 电量百分比 0–100，驱动圆环弧长；≤15% 判为 critical（红色呼吸），16–30% 为 low（琥珀） |
| `mv` | int | 电池电压 mV，界面换算成 V 显示；3S 锂电 <10.5V 标红、<11.4V 标黄 |
| `charging` | bool | 充电中，仪表盘显示 ⚡ 闪烁 |
| `discharging` | bool | 放电中，状态读数显示「放电中」 |

后端未提供电流/功率字段，故仪表盘不显示瓦数，仅以电压 + 电量为真实数据源。

`system` 对象字段（驱动后台的 Wi-Fi 雷达 / 运行·堆内存双环 HUD 仪表）：

| 字段 | 类型 | 说明 |
|---|---|---|
| `wifi_rssi` | int | STA 信号强度 dBm；`0` 表示未连接。雷达按 -30(满)..-90(空) 映射弧长并分级着色 |
| `uptime` | string | 累计运行时长 `"1d 2h 3m 4s"`；环表按距下次整天的天内进度显示，中心显示天数 |
| `heap_free_kb` | int | 当前空闲堆 KB（含 PSRAM，与 `heap_total_kb` 同口径） |
| `heap_total_kb` | int | 堆总量 KB（`MALLOC_CAP_8BIT`），作为 free/total 真实分母，供前端环形表使用 |
| `heap_min_kb` | int | 历史最低空闲堆 KB |

`motor` 对象的 `horizontal`（度，0–360）与 `vertical`（度，±90）驱动后台双轴刻度罗盘指针；`busy` / `horizontal_busy` / `vertical_busy` / `rpm` 为扩展字段，客户端可忽略。

## GET /api/wakeword

返回当前唤醒词配置：

```json
{
  "ok": true,
  "pinyin": "mo si",
  "display": "MOSS",
  "threshold": 20,
  "applied": true,
  "engine": "multinet",
  "runtime_changeable": true
}
```

`engine` 为 `wakenet-fixed` 时不可运行时改词，`runtime_changeable` 为 `false`。

## POST /api/wakeword

修改唤醒词，NVS 持久化 + 运行时应用：

```json
{ "pinyin": "ni hao mo si", "display": "MOSS", "threshold": 20 }
```

恢复默认 MOSS：

```json
{ "reset": true }
```

响应中的 `applied` 表示是否已在引擎即时生效。详见 [自定义唤醒词](Wake-Word)。

## POST /api/led

切换灯效或调整亮度。**两条灯链可分别控制**（主灯链 GPIO48×4 / 副灯链 GPIO7×2）：

```json
{
  "target": "sub",
  "effect": "breath",
  "color": "#ff0000",
  "period_ms": 2000,
  "brightness": 204
}
```

| 字段 | 说明 |
|---|---|
| `target` | `main`（只控制主灯链）/ `sub`（副灯链独立控制）/ `both`（整机，默认，兼容旧接口） |
| `effect` | 灯效名，见下表；`auto` 恢复设备状态灯效（`target=sub` 表示清除副链覆盖、恢复镜像主链，也可写 `mirror`） |
| `color` | `#RRGGBB` 或十进制整数，默认 `#00ffff` |
| `period` / `period_ms` | 周期毫秒，两者都接受，默认 1000，钳位 50~10000 |
| `brightness` | 亮度 0~255，作用于 `target` 对应灯链；仅传 `brightness` 时只调整亮度，不切换当前效果 |

效果可选：

```text
auto         恢复设备状态灯效（清除手动覆盖，天眼红灯仍优先）
off
solid
blink
breath
rainbow
chase
knightrider
pulse        一次性脉冲（播放后自动回到设备状态灯效；副链上以 breath 常驻实现）
```

行为说明：

- `target=main` 只改主链；若副链未独立覆盖，副链继续镜像主链；
- `target=sub` 后副链进入独立模式，使用自己的效果/颜色/周期/亮度与计时，主链或设备状态变化不再影响副链；
- `target=both` 会清除副链独立覆盖、两链统一；
- 天眼红灯（等级 1/2）与红灯渐灭期间强制两链同步红色，副链独立覆盖暂时让位，红灯结束后恢复。

非法 `effect` / `target` 返回 `400`；操作写入审计日志。
`GET /api/led` 与 `GET /api/status` 的 `led` 对象返回主链 `effect/color/period_ms/brightness/overlay/red_breath_level`，以及副链 `sub_override/sub_effect/sub_color/sub_period_ms/sub_brightness`（未覆盖时 `sub_effect="mirror"`）。

## POST /api/led/red

设置天眼红灯等级：

```json
{
  "level": 2
}
```

| 值 | 含义 |
|---:|---|
| 0 | 关闭 |
| 1 | 呼吸 |
| 2 | 常亮 |

## POST /api/motor

转动云台：

```json
{
  "axis": "horizontal",
  "angle": 30,
  "direction": 1,
  "speed": 5
}
```

| 字段 | 说明 |
|---|---|
| `axis` | `horizontal` / `vertical` / `both` |
| `angle` | 目标角度或相对角度，按当前实现解释 |
| `direction` | `-1` 或 `1` |
| `speed` | 转速等级 |

## POST /api/motor/stop

停止电机：

```json
{}
```

## POST /api/skyeye

启动或停止天眼：

```json
{
  "running": true
}
```

启动时天眼红灯设置为常亮，停止时渐灭。启动失败（摄像头不可用或 80 端口被占用）返回 `ok:false`，不会进入运行状态。

## POST /api/reboot

重启设备：

```json
{}
```

前端会要求二次确认。后端重启后连接将断开。

## POST /api/factory/reset

恢复出厂设置。前端要求手动输入 `FACTORY`，后端同时校验 `confirm` 字段，双重防误触：

```json
{ "confirm": "FACTORY" }
```

后端按白名单擦除 MOSS 自定义配置命名空间（见下表），随后自动重启。返回 `erase_failed` 表示擦除失败的命名空间数量，`0` 为全部成功。

| 命名空间 | 恢复内容 |
| --- | --- |
| `admin` | 后台口令回到 `moss-550w`，清除只读 / 仅局域网限制 |
| `moss_ww` | 唤醒词与阈值 |
| `moss_cam` | 相机分辨率 / 帧率 / 画质 |
| `moss_motor` | 电机速度、姿态预设与基准角 |
| `moss_time` | 时区、NTP 服务器与自动校时开关 |
| `moss_mqtt` | MQTT Broker 与 Discovery 设置 |
| `moss_disp` | OLED 显示方向与熄屏时间 |

**刻意保留**（避免恢复后掉线 / 脱绑 / 需重新配网）：`factory`（出厂硬件信息）、`sys_activation`（小智云端绑定）、`sys_pwd`（运动控制密码）、以及框架的 Wi-Fi 凭据。灯效颜色、天眼推流不持久化，重启即回到默认状态。

前端在成功响应后清除本地会话 token；设备重启后需用默认口令重新登录。

## curl 示例

以下示例中的 `<设备IP>` 替换为串口日志打印的设备地址。IDF v6 下 mDNS 不可用，`moss-admin.local` 无法解析。

查询状态：

```bash
curl http://<设备IP>:8080/api/status
```

切换呼吸灯：

```bash
curl -X POST http://<设备IP>:8080/api/led \
  -H "Content-Type: application/json" \
  -d '{"effect":"breath","color":"#00ffff","period_ms":2000}'
```

转动水平轴：

```bash
curl -X POST http://<设备IP>:8080/api/motor \
  -H "Content-Type: application/json" \
  -d '{"axis":"horizontal","angle":30,"direction":1,"speed":5}'
```

启动天眼：

```bash
curl -X POST http://<设备IP>:8080/api/skyeye \
  -H "Content-Type: application/json" \
  -d '{"start":true}'
```

---

## 鉴权（V3.0 起）

除 `GET /` 与 `OPTIONS` 外，所有接口都需要登录后的会话 token：

1. `POST /api/login`，请求体 `{"password":"moss-550w"}`（首次启动默认口令，立即用 `/api/password` 修改）。
2. 响应返回 `{"ok":true,"token":"<32位十六进制>","ttl_s":1800}`，同时下发 `moss_token` HttpOnly Cookie。
3. 后续请求任选其一携带 token：
   - 请求头 `X-Auth-Token: <token>`
   - 或浏览器自动携带的 Cookie `moss_token`
4. 所有 `POST` 还必须带 CSRF 头 `X-Requested-With: MOSS-Admin`。

未登录返回 `401`；缺少 CSRF 头、来源 IP 非局域网（`lan_only` 开启时）或处于只读模式时返回 `403`。

```bash
# 登录拿 token
TOKEN=$(curl -s -X POST http://<设备IP>:8080/api/login \
  -H "Content-Type: application/json" -H "X-Requested-With: MOSS-Admin" \
  -d '{"password":"moss-550w"}' | jq -r .token)

# 带鉴权查询状态
curl -H "X-Auth-Token: $TOKEN" http://<设备IP>:8080/api/status

# 带鉴权 + CSRF 执行写操作
curl -X POST http://<设备IP>:8080/api/led \
  -H "Content-Type: application/json" -H "X-Auth-Token: $TOKEN" -H "X-Requested-With: MOSS-Admin" \
  -d '{"effect":"breath","color":"#00ffff","period_ms":2000}'
```

## 新增接口

### POST /api/logout

注销当前会话令牌，清除 `moss_token` Cookie。

### GET /api/security / POST /api/security

读取或修改安全设置：

```json
{ "read_only": false, "lan_only": true }
```

- `read_only=true` 时除登录/注销外的所有 `POST` 返回 `403`；
- `lan_only=true` 时非 RFC1918/回环来源返回 `403`。

### POST /api/password

修改管理员口令（口令加盐 SHA256 存 NVS，不存明文）：

```json
{ "old": "moss-550w", "new": "my-new-pass" }
```

### GET /api/logs

返回最近 32 条后台操作日志与最近 32 条 MCP 工具调用日志：

```json
{
  "ok": true,
  "logs": [{"t": 12345, "ip": "192.168.31.20", "action": "led", "detail": "effect=breath", "ok": true}],
  "mcp":  [{"t": 12340, "tool": "self.SkyEye.start", "detail": "started"}]
}
```

### GET /api/runtime-log / DELETE /api/runtime-log

设备**运行日志**（捕获 `esp_log` 串口输出，供后台「运行日志」面板远程查看）。环形缓冲 64 条，启动后台之后的日志才会被捕获，更早的启动日志仍需串口查看。

`GET` 查询参数（均可选）：

| 参数 | 说明 |
|---|---|
| `since` | 只返回序号大于该值的条目（增量轮询，默认 0 返回全部） |
| `limit` | 最多返回条数（默认不限，前端每 2 秒取 200 条） |
| `level` | 最低级别 `0=V 1=D 2=I 3=W 4=E`（默认不过滤） |

```json
{
  "ok": true,
  "entries": [
    {"seq": 128, "t": 45320, "lvl": 2, "tag": "admin_server", "msg": "I (45320) admin_server: Admin server started on port 8080"}
  ],
  "count": 64,
  "latest": 128
}
```

`lvl` 为数字级别，`seq` 全局自增（清空后不回退，便于增量轮询）。`DELETE` 清空缓冲（只读模式下拒绝），返回 `{"ok":true,"message":"runtime log cleared"}`。

> 实现说明：通过 `esp_log_set_vprintf`（IDF v6 位于 `esp_log_write.h`）挂钩子旁路采集，同时把日志转发给原回调，串口输出不受影响。钩子内禁止再调用 `ESP_LOG*`（避免递归）。

### GET /api/config/export / POST /api/config/import

导出/导入可持久化配置，字段包括：

```json
{
  "wakeword": { "pinyin": "xiaoaitongxue", "display": "小爱同学", "threshold": 60 },
  "camera":   { "resolution": "vga", "fps": 10, "quality": 16 },
  "motor":    { "rpm": 5 },
  "led":      { "red_breath_level": 0, "brightness": 255 },
  "security": { "read_only": false, "lan_only": true },
  "ota":      { "channel": "esp-550w-local", "board": "esp-550w" }
}
```

导入时缺失字段保持原值；`camera` 修改会立即应用到摄像头。

### GET /api/camera / POST /api/camera

读取或修改摄像头参数：

```json
{ "resolution": "vga", "fps": 10, "quality": 16 }
```

- `resolution`：`qvga`(320x240) / `vga`(640x480) / `svga`(800x600) / `hd`(1280x720)
- `fps`：5~25（天眼推流帧间隔）
- `quality`：4~32（JPEG 质量，越小越清晰）

### GET /api/track

查询人形追踪状态：

```json
{
  "ok": true,
  "running": true,
  "has_target": true,
  "track_id": 1,
  "cx": 0.52, "cy": 0.48,
  "missed": 0,
  "frames": 120,
  "fps": 6.4,
  "kp_x100": 150, "ki_x100": 15, "kd_x100": 12,
  "kp_x10": 15, "deadzone_x100": 5, "threshold_x100": 55,
  "angle_h": 3.2, "angle_v": -1.1,
  "target_h": 4.8, "target_v": -1.1,
  "err_h": 4.2, "err_v": 0.4,
  "rate_h": 10.6, "rate_v": 0.0,
  "saturated": false,
  "tilt_enabled": true
}
```

- `running`：追踪任务是否运行；
- `has_target` / `track_id`：是否锁定目标及其轨迹 ID；
- `cx` / `cy`：目标中心（归一化 0~1）；
- `fps`：实测帧率；`kp_x100`/`ki_x100`/`kd_x100`：闭环 PID 增益 ×100（`kp_x10` 仅作旧前端兼容保留）；
- `deadzone_x100`：死区 ×100；`threshold_x100`：检测置信度 ×100；
- `angle_h`/`angle_v`：云台当前角度（相对追踪起点，度）；`target_h`/`target_v`：闭环目标角度（度）；
- `err_h`/`err_v`：视线角误差（度，正 = 目标偏右/偏下）；`rate_h`/`rate_v`：PID 角速度指令（度/秒）；
- `saturated`：任一轴触发速度限幅或软限位；`tilt_enabled`：垂直轴跟随开关。

### POST /api/track

开启/关闭追踪或调整参数（只传需要改的字段即可，其余保持当前值）：

```json
{ "start": true }
{ "start": false }
{ "kp_x100": 150, "ki_x100": 15, "kd_x100": 12, "deadzone_x100": 5 }
{ "threshold_x100": 55, "tilt": 1 }
```

- `start`：1/true 开启，0/false 关闭；
- `kp_x100`：比例增益 10~500（即 0.10~5.00 1/s，默认 150）；
- `ki_x100`/`kd_x100`：积分/微分增益 0~500（默认 15 / 12）；
- 旧字段 `kp_x10`/`ki_x10`/`kd_x10` 仍兼容（数值 ÷10）；
- `deadzone_x100`：死区 ×100（0~30，默认 5 即 ±5% 画面）；
- `threshold_x100`：检测置信度 ×100（5~95）；
- `tilt`：1 开启垂直轴跟随，0 关闭。

详见[人形追踪](Person-Tracking)。

---

## GET / POST /api/time

设备时间、时区与 NTP 配置。

**GET /api/time** 返回：

```json
{
  "ok": true,
  "synced": true,
  "epoch": 1797444000,
  "local_time": "2026-12-17 02:00:00",
  "tz_offset_min": 480,
  "ntp_server": "ntp.aliyun.com",
  "auto_sync": true
}
```

- `synced`：系统时间是否已有效（> 2020-09-13；未对时 OLED 显示 `--:--`）；
- `epoch`：UTC 秒；`local_time`：按当前时区格式化；
- `tz_offset_min`：相对 UTC 的分钟偏移，默认 `480`（UTC+8），范围 `-720..840`；
- `ntp_server`：默认 `ntp.aliyun.com`（字母数字 `. - _`，1..63 字符）；
- `auto_sync`：联网拿到 IP 后是否自动启动 SNTP（每小时重同步）。

**POST /api/time**（需要登录 + CSRF 头，任意字段缺省保持原值）：

```json
{ "tz_offset_min": 480, "ntp_server": "ntp.aliyun.com", "auto_sync": true, "sync_now": true }
```

- `sync_now: true` 立即向 NTP 服务器同步一次（不受 `auto_sync=false` 限制）；
- 时区修改立即 `setenv("TZ") + tzset()` 生效并持久化到 NVS（`moss_time`）；
- 小智 OTA 的 `server_time` 仍会写入 UTC 时间（已由时区统一转本地，不叠加双重偏移）。

## GET / POST /api/display

OLED 方向与无操作熄屏设置。

**GET /api/display** 返回：

```json
{
  "ok": true,
  "oled": true,
  "orientation": 0,
  "orientation_name": "normal",
  "idle_timeout_sec": 30,
  "screen_on": true
}
```

- `orientation`：`0` 正常、`1` 180° 翻转、`2` 左右镜像、`3` 上下镜像（SSD1306 仅支持镜像/翻转，不支持 90° 旋转）；
- `idle_timeout_sec`：`0` 表示常亮，否则 `5..3600` 秒，默认 `30`；
- `oled=false` 表示 OLED 初始化失败（降级为 NoDisplay），此时写操作返回 `503`。

**POST /api/display**（可只传一个字段）：

```json
{ "orientation": 1, "idle_timeout_sec": 60 }
```

修改立即写 SSD1306（`esp_lcd_panel_mirror` + 强制整屏重刷）并持久化到 NVS（`moss_disp`）。

## GET / POST /api/mqtt

MQTT / Home Assistant Discovery 配置与状态。

**GET /api/mqtt** 返回：

```json
{
  "ok": true,
  "enabled": true,
  "host": "192.168.1.10",
  "port": 1883,
  "username": "moss",
  "password_set": true,
  "client_id": "",
  "resolved_client_id": "moss550w-a1b2c3",
  "discovery_prefix": "homeassistant",
  "connected": true,
  "status": "connected",
  "last_error": "",
  "base_topic": "moss550w_a1b2c3",
  "entities": 16
}
```

- `status`：`disabled` / `connecting` / `connected` / `error`；错误原因见 `last_error`；
- 密码只返回 `password_set`，不会回显原文；
- `base_topic` 由 MAC 后 3 字节生成；`entities` 为自动发现的实体数量（详见 [Home Assistant 接入](Home-Assistant)）。

**POST /api/mqtt**（任意字段缺省保持原值；`password` 省略即保持旧密码）：

```json
{
  "enabled": true,
  "host": "192.168.1.10",
  "port": 1883,
  "username": "moss",
  "password": "secret",
  "client_id": "",
  "discovery_prefix": "homeassistant"
}
```

- `host` 只填主机名/IP（不含 `mqtt://` 与端口）；端口 `1..65535`；
- `client_id` 留空自动生成，非空仅允许字母数字 `_ -`（≤32 字符）；
- `discovery_prefix` 默认 `homeassistant`，允许字母数字 `_ - /`（≤32 字符）；
- 保存后持久化到 NVS（`moss_mqtt`），后台 worker 任务自动重连，无需重启设备。

## 错误码约定

MCP 工具返回统一以 `[E_XXX]` 开头，便于日志与自动化测试识别：

| 前缀 | 含义 |
|---|---|
| `[E_INVALID_PARAM]` | 参数越界或格式错误 |
| `[E_MOTOR_BUSY]` | 步进电机正忙 |
| `[E_BUSY]` | 其他独占动作进行中 |
| `[E_CONFLICT]` | 资源冲突（端口/摄像头/动作互斥） |
| `[E_AUTH_FAILED]` | 口令或授权校验失败 |
| `[E_NOT_RUNNING]` | 目标服务未运行 |
| `[E_NOT_FOUND]` | 预设/配置项不存在 |
| `[E_INTERNAL]` | 内部失败 |

## 本地 OTA 接口（moss-ota.local）

## 手动 OTA 升级

Web 管理后台 `:8080` 的固件升级卡可流式上传原始 `.bin`，或提交局域网 HTTP 固件地址。所有后台端点都需要有效登录 token；POST 还需 `X-Requested-With: MOSS-Admin`，并受 LAN-only / 只读设置限制。

| 方法 | 路径 | 请求 | 说明 |
|---|---|---|---|
| POST | `/api/ota/upload` | 原始固件流；`X-OTA-Force: 1` 可选；`X-Firmware-SHA256` 可选 | 流式上传，成功后自动重启 |
| POST | `/api/ota/url` | JSON `{"url":"http://...","force":false}` | 设备后台任务下载并安装；仅允许 HTTP |
| GET | `/api/ota/status` | — | 返回 `active`、`written`、`total`、`percent`、版本/分区、`rollback_available`、`last_error` |
| POST | `/api/ota/rollback` | 空 JSON | 仅当当前固件处于 `PENDING_VERIFY` 时回滚并重启 |

两种升级入口与本地 `/upload` 共用同一校验与写入会话，校验工程名 `MOSS-550W`、分区容量、递增版本（除非 force）以及可选 SHA256。URL 下载使用流式处理，不将整包放入内存。

## 本地 OTA 接口（moss-ota.local）

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/` | OTA 上传页（支持进度条、回滚按钮） |
| GET | `/Now` | 当前固件信息（含 `channel`、`board`、`rollback_available`、`target_size`） |
| GET | `/status` | 服务状态 + 上传进度（`ota_active` / `ota_written` / `ota_total` / `ota_percent` / `last_error`） |
| POST | `/upload` | 上传固件（见下方校验规则） |
| POST | `/rollback` | 回滚待确认固件（PENDING_VERIFY 状态） |

`/upload` 校验规则：

1. `Content-Length` 必须在合法范围：不小于镜像头 288 字节，不超过目标 OTA 分区容量（否则 `413`）；
2. 镜像头魔数必须为 `0xE9` 且 `esp_app_desc_t` 魔数 `0xABCD5432` 正确（否则 `400`）；
3. 固件工程名必须为 `MOSS-550W`，拒绝其它板型/官方固件混刷（否则 `400`）；
4. 固件版本必须高于当前运行版本；同版本/降级需要 `X-OTA-Force: 1`（否则 `409`）；
5. 可选请求头 `X-Firmware-SHA256`（64 位十六进制）做整包校验，不匹配则 `400` 并 abort；
6. 写入完成需 `esp_ota_set_boot_partition` 成功才重启；失败路径全部 `esp_ota_abort`，不影响当前运行固件；
7. 新固件启动后由 `LocalOtaConfirmBoot()` 标记有效并取消回滚；未确认前可通过 `/rollback` 回滚。
