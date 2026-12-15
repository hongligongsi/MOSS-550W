# 天眼 MJPEG 推流

天眼模块把 OV2640 的 JPEG 帧通过标准 `multipart/x-mixed-replace` 响应推送到浏览器，适合局域网实时查看。

## 1. 访问地址

天眼启动后默认监听 80 端口：

```text
http://moss-admin.local/           # 简易观看页
http://moss-admin.local/stream     # MJPEG 视频流
http://moss-admin.local/snapshot   # 当前 JPEG 快照
http://moss-admin.local/status     # 状态 JSON
```

无 mDNS 时：

```text
http://<设备IP>/
http://<设备IP>/stream
http://<设备IP>/snapshot
http://<设备IP>/status
```

> 主机名统一使用 `moss-admin.local`。ESP-IDF mDNS 同时只维护一个主机名，因此后台 `:8080` 和天眼 `:80` 通过端口区分。

## 2. 启动方式

### MCP 工具

```text
self.SkyEye.start
self.SkyEye.stop
self.SkyEye.get_status
self.SkyEye.get_ip
```

### Web 后台

打开：

```text
http://moss-admin.local:8080
```

在「天眼与系统」卡片中点击「开启天眼」。页面会显示：

- 实时画面；
- 推流 URL；
- 当前客户端数量；
- 独立直播页入口；
- 快照入口。

### REST API

```bash
curl -X POST http://moss-admin.local:8080/api/skyeye \
  -H "Content-Type: application/json" \
  -d '{"start":true}'
```

停止：

```bash
curl -X POST http://moss-admin.local:8080/api/skyeye \
  -H "Content-Type: application/json" \
  -d '{"start":false}'
```

## 3. 视频参数

| 项目 | 默认值 |
|---|---|
| 编码 | JPEG |
| 分辨率 | VGA 640×480 |
| 帧间隔 | 100ms |
| 帧率 | 约 10fps |
| 最大客户端数 | 2 |
| HTTP 端口 | 80 |
| 管理端口 | 8080 |

帧率与分辨率可以在代码中调整。提高分辨率或帧率前，应评估 PSRAM、CPU 和 WiFi 带宽。

## 4. MJPEG 帧格式

每个 JPEG 帧使用固定边界：

```text
--mossframe
Content-Type: image/jpeg
Content-Length: <JPEG字节数>

<JPEG数据>
```

浏览器收到完整 JPEG 后立即显示，然后继续接收下一帧。

## 5. 帧缓冲生命周期

OV2640 驱动返回的 `camera_fb_t` 来自有限的 PSRAM 帧缓冲池。推流流程采用：

```text
esp_camera_fb_get()
  -> 复制 JPEG 到 std::string
  -> esp_camera_fb_return()
  -> 写入 HTTP socket
```

不能直接持有 `fb` 指针发送完整帧，否则网络阻塞期间会占用帧缓冲，最终导致抓帧失败或内存压力。

## 6. 客户端限制

最多允许 2 个 `/stream` 客户端：

1. Web 后台内嵌预览；
2. 独立直播页。

超出限制返回：

```text
HTTP 503
Retry-After: 3
```

`/snapshot` 和 `/status` 不占用流客户端名额。

## 7. 状态与红灯联动

| 事件 | 推流状态 | 天眼红灯 |
|---|---|---|
| 启动成功 | running | 常亮 |
| 启动失败 | stopped | 熄灭 |
| 主动停止 | stopped | 渐灭 |
| 本地 OTA 启动 | stopped | 渐灭 |
| 设备重启 | stopped | 由启动状态灯接管 |

启动失败场景包括：

- 摄像头未初始化；
- 80 端口被配网服务占用；
- HTTP 服务注册失败；
- mDNS 或路由注册异常。

失败时 MCP 和 Web API 都会返回错误，不会出现“假运行”。

## 8. 状态 JSON

```bash
curl http://moss-admin.local/status
```

响应示例：

```json
{
  "ok": true,
  "running": true,
  "clients": 1,
  "port": 80
}
```

管理后台 `GET :8080/api/status` 额外返回：

```json
{
  "skyeye": true,
  "skyeye_clients": 1,
  "skyeye_url": "http://192.168.1.100/stream"
}
```

## 9. 快照

```bash
curl http://moss-admin.local/snapshot -o snapshot.jpg
```

快照会重新抓取一帧 JPEG，不依赖正在运行的视频客户端。

## 10. 常见问题

### 页面一直黑屏

检查：

- 天眼是否启动成功；
- OV2640 是否初始化；
- 摄像头排线和供电；
- `/status` 是否返回 `running:true`；
- 串口是否持续出现 `capture failed`；
- 80 端口是否被其他服务占用。

### 返回 503

如果 `/stream` 返回 503：

- 天眼未运行；
- 已有 2 个视频客户端；
- 摄像头不可用。

先访问 `/status` 查看具体状态。

### 后台预览正常，但直播页 503

后台预览已经占用一个客户端名额。关闭预览或等待现有连接断开后再打开直播页。

### 画面卡顿

尝试：

- 降低分辨率到 QVGA；
- 增大帧间隔到 150~200ms；
- 降低 JPEG 质量压力；
- 改善 WiFi 信号；
- 减少同时连接的客户端。

### 停止后天眼红灯不灭

检查 `SetSkyEyeRunning(false)` 是否执行，以及 `MossLedStrip::SetRedBreathLevel(0)` 是否被调用。
