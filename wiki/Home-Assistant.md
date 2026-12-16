# Home Assistant 接入（MQTT Discovery）

固件内置 MQTT 客户端与 **Home Assistant MQTT Discovery**，不需要写自定义组件：设备连上 MQTT Broker 后会自动发布发现配置，HA 里直接出现 `MOSS 550W` 设备及其全部实体。

> 仅支持 `mqtt://` 明文连接（默认 1883 端口），未实现 TLS/证书校验；建议 Broker 部署在可信局域网或通过 VPN 访问，不要暴露到公网。摄像头画面未通过 MQTT 上报，可另用 HA 的 generic camera 读取天眼 MJPEG/快照地址（见第 6 节）。

## 1. 准备 Broker

- Home Assistant 加载项商店安装 **Mosquitto broker**（或使用已有的 EMQX / Mosquitto / 群晖等）；
- 在 HA「设置 → 设备与服务」确认已添加 **MQTT** 集成并连接到同一个 Broker；
- 给设备建一个账号（可在 Mosquitto 的 `logins`/配置里添加，或先用 HA 用户），记下地址、端口、用户名、密码。

## 2. 在设备后台配置

浏览器打开 `http://<设备IP>:8080` 登录（默认口令 `moss-550w`），找到「视觉与系统 → **Home Assistant**」卡片：

| 字段 | 说明 |
|---|---|
| 启用 MQTT | 打开后保存才会连接 |
| Broker 地址 | 只填主机名或 IP（如 `192.168.1.10`），**不要**带 `mqtt://` 或端口 |
| 端口 | 默认 `1883` |
| 用户名 / 密码 | 可选；密码留空表示保持原密码不变，接口不回显密码 |
| Discovery 前缀 | 默认 `homeassistant`，需与 HA MQTT 集成的发现前缀一致 |
| Client ID | 可选，留空自动生成 `moss550w-xxxxxx`（MAC 后 3 字节），只能含字母数字 `_` `-` |

保存后卡片会显示状态：`连接中… / 已连接 / 错误：原因`，以及主题前缀（如 `moss550w_a1b2c3`）与实体数（16 个）。配置写入 NVS，重启后自动重连（断线每 5 秒重试）。

等价的 REST 调用：

```bash
# 登录拿 token
TOKEN=$(curl -s -X POST http://192.168.1.50:8080/api/login \
  -H 'Content-Type: application/json' -d '{"password":"moss-550w"}' | python -c "import sys,json;print(json.load(sys.stdin)['token'])")

# 查询 MQTT 配置与连接状态
curl -s http://192.168.1.50:8080/api/mqtt -H "X-Auth-Token: $TOKEN"

# 保存配置（POST 需要 X-Requested-With 头；省略 password 表示保持原密码）
curl -s -X POST http://192.168.1.50:8080/api/mqtt \
  -H "X-Auth-Token: $TOKEN" -H 'X-Requested-With: MOSS-Admin' \
  -H 'Content-Type: application/json' \
  -d '{"enabled":true,"host":"192.168.1.10","port":1883,"username":"moss","password":"secret","discovery_prefix":"homeassistant"}'
```

## 3. 自动发现的实体（16 个）

HA「设置 → 设备与服务 → MQTT」里会出现设备 **MOSS 550W**（型号 `550W V3.0`，软件版本取固件 `FW_VERSION`）。

| 实体 | 类型 | 说明 / 命令 |
|---|---|---|
| 主灯链 | `light` | 开关、亮度 0~255、RGB 颜色；开灯使用常亮效果（会覆盖设备状态灯效） |
| 副灯链 | `light` | 同上，仅作用于 GPIO7×2 的副链（进入独立覆盖模式） |
| 人形追踪 | `switch` | 开/关本地行人检测 + PID 云台跟随 |
| 天眼推流 | `switch` | 开/关 MJPEG 推流（启动时天眼红灯自动常亮，停止渐灭） |
| 天眼红灯 | `switch` | 开=红灯常亮，关=熄灭恢复普通灯效 |
| 云台水平角度 | `number` | -120°~120°，下发绝对目标角（云台忙时该次命令忽略） |
| 云台垂直角度 | `number` | -45°~45°，同上 |
| 电池电量 | `sensor` | 百分比（`device_class: battery`） |
| 电池电压 | `sensor` | mV（诊断类） |
| WiFi 信号 | `sensor` | dBm（诊断类） |
| 芯片温度 | `sensor` | ESP32-S3 内置温度传感器（诊断类） |
| 空闲内存 | `sensor` | KB（诊断类） |
| 运行时间 | `sensor` | 秒（诊断类） |
| 锁定人形目标 | `binary_sensor` | 追踪运行且锁定目标时为 ON（`occupancy`） |
| 重启设备 | `button` | 按下后延迟重启（等同后台「重启设备」） |
| 云台回中 | `button` | 两轴转到 0° |

> 状态每 5 秒上报一次，执行命令后会立即刷新；实体 ID 由 HA 按名称生成（如 `light.moss_550w_zhu_deng_lian`），以你 HA 里实际显示为准。

## 4. 主题与报文

设节点名 `<node>` 为 `moss550w_<mac6>`（如 `moss550w_a1b2c3`），在后台「主题前缀」处可以看到：

| 用途 | 主题 |
|---|---|
| 可用性（LWT） | `<node>/availability`：`online` / `offline`（retained，掉线由 Broker 代发 offline） |
| HA 发现配置 | `<prefix>/<component>/<node>_<object>/config`（retained） |
| 主/副灯链 | `<node>/led_main/set`、`<node>/led_sub/set` → 状态 `<node>/led_main/state`、`<node>/led_sub/state` |
| 开关类 | `<node>/tracking/set`、`<node>/skyeye/set`、`<node>/red_light/set`（`ON`/`OFF`），状态在对应 `/state` |
| 云台角度 | `<node>/pan/set`、`<node>/tilt/set`（数字如 `30`），状态 `<node>/pan/state`、`<node>/tilt/state` |
| 传感器 | `<node>/battery/state`、`battery_voltage/state`、`wifi_rssi/state`、`chip_temp/state`、`free_heap/state`、`uptime/state` |
| 目标锁定 | `<node>/tracking_locked/state`（`ON`/`OFF`） |
| 按钮 | `<node>/button/reboot/set`、`<node>/button/gimbal_center/set`（载荷 `PRESS`） |

灯链使用 HA 的 **JSON schema**，下行示例：

```json
{"state": "ON"}
{"state": "OFF"}
{"brightness": 128}
{"color": {"r": 255, "g": 0, "b": 0}}
{"state": "ON", "brightness": 200, "color": {"r": 0, "g": 255, "b": 255}}
```

状态上报示例：

```json
{"state":"ON","brightness":255,"color_mode":"rgb","color":{"r":0,"g":255,"b":255}}
```

命令行手动测试（`mosquitto_pub`）：

```bash
# 主灯链常亮红色（HA 里的 light 实体就是发这个 JSON 到 led_main/set）
mosquitto_pub -h 192.168.1.10 -t 'moss550w_a1b2c3/led_main/set' -m '{"state":"ON","color":{"r":255,"g":0,"b":0}}'
# 云台转到水平 30°
mosquitto_pub -h 192.168.1.10 -t 'moss550w_a1b2c3/pan/set' -m '30'
# 开启追踪
mosquitto_pub -h 192.168.1.10 -t 'moss550w_a1b2c3/tracking/set' -m 'ON'
```

## 5. 可直接复制的自动化示例

**检测到人形 → 副链呼吸红灯 + 通知手机**（HA 自动化 YAML）：

```yaml
alias: MOSS 检测到人形时提示
trigger:
  - platform: state
    entity_id: binary_sensor.moss_550w_suo_ding_ren_xing_mu_biao
    to: "on"
action:
  - service: light.turn_on
    target:
      entity_id: light.moss_550w_fu_deng_lian
    data:
      rgb_color: [255, 0, 0]
      brightness: 180
  - service: notify.mobile_app_phone
    data:
      message: "MOSS 550W 发现人形目标并已锁定"
```

**电量低于 20% 提醒**：

```yaml
alias: MOSS 电量低
trigger:
  - platform: numeric_state
    entity_id: sensor.moss_550w_dian_chi_dian_liang
    below: 20
action:
  - service: notify.mobile_app_phone
    data:
      message: "MOSS 550W 电量低于 20%，请及时充电"
```

**HA 面板按钮调用云台回中**：`button.press` → `button.moss_550w_yun_tai_hui_zhong`。

> 实体 ID 里的中文名称会被 HA 转成拼音，请以开发者工具 → 状态里实际 entity_id 为准。

## 6. 把天眼画面接进 HA（可选）

MQTT Discovery 不含摄像头实体。可先用后台开启天眼，然后在 `GET /api/status` 里取 `skyeye_url`（形如 `http://<IP>/stream`，端口默认 80，以实际返回为准），在 HA 里用 Generic Camera 集成：

- Still Image URL：把 `skyeye_url` 末尾的 `/stream` 换成 `/snapshot`
- Stream Source：`skyeye_url` 本身（MJPEG）

具体访问方式见 [天眼 MJPEG 推流](SkyEye-Streaming)。

## 7. 故障排查

| 现象 | 排查 |
|---|---|
| 状态「已禁用」 | 开关未打开，或 Broker 地址为空 |
| 状态「错误：network errno=...」 | Broker 地址/端口不通、WiFi 未联网或防火墙拦截 1883 |
| 状态「错误：broker 拒绝连接（code=5）」 | 用户名或密码错误，或 Client ID 冲突/被禁用 |
| 已连接但 HA 不出现设备 | HA 的 MQTT 集成是否连到同一个 Broker；Discovery 前缀是否与 HA 配置一致（默认 `homeassistant`）；看 `mosquitto_sub -h <broker> -t 'homeassistant/#' -v` 是否有 retained 配置 |
| 实体显示不可用 | 检查 `<node>/availability` 是否为 `online`；设备掉线会由 LWT 发 `offline` |
| 灯链控制无反应 | 天眼红灯优先级最高；红灯亮时会覆盖主/副灯链手动灯效 |
| MQTT 密码忘记 | 后台密码框留空表示保持不变；要清空可调用接口显式传 `"password":""` |
| 改了 Discovery 前缀旧实体还在 | MQTT retained 配置不会自动删除，请在 HA MQTT 集成里删除旧设备/实体（或 `mosquitto_pub -r -n -t '旧前缀/...'`） |

## 8. 相关源码

| 文件 | 职责 |
|---|---|
| `main/boards/esp-550w/moss_mqtt.h/.cc` | esp-mqtt 客户端、worker 任务、命令处理、Discovery 发布、状态上报 |
| `main/boards/esp-550w/net_config_logic.h` | MQTT/时区/屏幕配置的纯逻辑校验（含主机名、前缀、ClientID 等规则） |
| `main/boards/esp-550w/admin_server.cc` | `GET/POST /api/mqtt` 配置接口 |
| `main/boards/esp-550w/admin_page.html` | 后台「Home Assistant」卡片 |
| `main/CMakeLists.txt` | 追加 `espressif__mqtt` 组件依赖（已由 `78/esp-ml307` 间接拉取） |
