# 天眼 MJPEG 推流

天眼模块把 OV2640 的 JPEG 帧通过标准 `multipart/x-mixed-replace` 响应推送到浏览器，适合局域网实时查看。

## 1. 访问地址

天眼启动后默认监听 80 端口（**用设备 IP 访问**）：

```text
http://<设备IP>/           # 简易观看页
http://<设备IP>/stream     # MJPEG 视频流
http://<设备IP>/snapshot   # 当前 JPEG 快照
http://<设备IP>/status     # 状态 JSON
```

> IDF v6 下 mDNS 不可用，`moss-admin.local` 无法解析，请一律使用串口日志中打印的设备 IP。后台 `:8080` 与天眼 `:80` 靠端口区分。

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
http://<设备IP>:8080
```

在置顶的「天眼 SKY-EYE」卡片中点击「开启天眼」。页面会显示：

- 卡片内嵌实时画面，同时**自动弹出观看页大画面**（可用「开启时自动弹大窗」开关关闭）；
- 推流 URL；
- 当前客户端数量；
- 独立直播页 / 快照入口（弹窗被拦截时的兜底）。

### REST API

```bash
curl -X POST http://<设备IP>:8080/api/skyeye \
  -H "Content-Type: application/json" \
  -d '{"start":true}'
```

停止：

```bash
curl -X POST http://<设备IP>:8080/api/skyeye \
  -H "Content-Type: application/json" \
  -d '{"start":false}'
```

## 3. 视频参数

### 五档清晰度（v3.2.0）

天眼图传新增五档清晰度，可在后台「天眼」卡片、直播页底部按钮、`POST /api/skyeye {"preset":...}`、推流端 `POST /quality` 或 MCP `self.SkyEye.set_quality` 随时切换，立即生效并保存到 NVS（`moss_cam/sky_preset`），重启保持：

| 档位 | key | 分辨率 | 帧率 | JPEG 质量 | 适用 |
|---|---|---|---|---|---|
| 极速 | `fast`（0） | QVGA 320×240 | 20fps | 24 | 带宽最低、动作预览 |
| 流畅 | `smooth`（1，默认） | VGA 640×480 | 15fps | 18 | 日常观看均衡 |
| 跟随同档 | `follow`（2） | 跟随「摄像头配置」 | 跟随 | 跟随 | 与 `/api/camera` 联动 |
| 高清 | `hd`（3） | SVGA 800×600 | 12fps | 13 | 细节优先 |
| 超清 | `ultra`（4） | HD 1280×720（OV2640 实际输出上限内） | 8fps | 10 | 画质最好、带宽最高 |

固定参数：

| 项目 | 默认值 |
|---|---|
| 编码 | JPEG |
| 最大客户端数 | 2 |
| HTTP 端口 | 80 |
| 管理端口 | 8080 |

帧率与分辨率也可以经 `/api/camera` 单独设置；「跟随同档」档位即直接采用该配置。提高分辨率或帧率前，应评估 PSRAM、CPU 和 WiFi 带宽。

### 推流稳定性（v3.2.0 修复）

- 启动时序：`Start` 先清理残留服务句柄，再应用档位参数（失败回退 `CameraConfig`），最后注册路由并置运行态，避免"启动了但抓不到帧"；
- 无效连接自动回收：每帧发送前用 `recv(MSG_PEEK|MSG_DONTWAIT)` 探测对端是否断开，配 `SO_SNDTIMEO` 与 20 秒发送超时，卡死/断开的观看端自动清理（`/status` 中 `stale_reclaims` 计数）；
- 观看端看门狗 + 指数退避：直播页 10/12 秒无帧自动重连，重试间隔 2s→4s→8s→15s，可点「立即重连」，切档后自动重连并刷新画面；
- 无人观看自动降速：`clients=0` 时不抓帧，`effective_fps=0`，降低 CPU 与发热。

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
curl http://<设备IP>/status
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
curl http://<设备IP>/snapshot -o snapshot.jpg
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
