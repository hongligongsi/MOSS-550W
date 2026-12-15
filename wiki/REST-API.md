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
  "battery": 87,
  "motor": {
    "horizontal": 90,
    "vertical": 45
  },
  "skyeye": false,
  "skyeye_clients": 0,
  "skyeye_url": "http://192.168.1.100/stream",
  "red_level": 0
}
```

字段可能随版本增加，客户端应忽略未知字段。

## POST /api/led

切换灯效：

```json
{
  "effect": "breath",
  "color": "#00ffff",
  "period_ms": 2000
}
```

效果可选：

```text
off
solid
blink
breath
rainbow
chase
knightrider
pulse
```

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

## curl 示例

查询状态：

```bash
curl http://moss-admin.local:8080/api/status
```

切换呼吸灯：

```bash
curl -X POST http://moss-admin.local:8080/api/led \
  -H "Content-Type: application/json" \
  -d '{"effect":"breath","color":"#00ffff","period_ms":2000}'
```

转动水平轴：

```bash
curl -X POST http://moss-admin.local:8080/api/motor \
  -H "Content-Type: application/json" \
  -d '{"axis":"horizontal","angle":30,"direction":1,"speed":5}'
```

启动天眼：

```bash
curl -X POST http://moss-admin.local:8080/api/skyeye \
  -H "Content-Type: application/json" \
  -d '{"running":true}'
```
