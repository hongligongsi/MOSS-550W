# Web 管理后台

设备内置一个独立 Web 管理后台，用于调试固件和外设。

## 1. 访问地址

在设备本机打开（同源，零配置）：

```text
http://<设备IP>:8080
```

> 注：ESP-IDF v6 已移除独立 mDNS 组件，默认不提供 `moss-admin.local` 域名，
> 请用设备 IP 访问。设备 IP 会打印在串口日志中。

Windows、macOS、Linux 和手机浏览器通常都可以访问。

### 从电脑预览页直连真机

`admin_page.html` 源文件可以直接用浏览器打开预览。此时页面没有后端，状态会显示"离线"。要用这个静态页读取真机数据：

1. 在页面顶部"设备地址"栏输入设备地址，如 `192.168.1.50:8080`（无需写 `http://`）；
2. 点击"连接"，所有 API 请求即打到该设备；
3. 地址会保存在浏览器 localStorage，下次打开自动带出；
4. 留空则为同源模式（页面由设备自己托管时）。

跨域 POST 已由后端的 `OPTIONS /*` 预检路由支持（`Access-Control-Allow-Origin: *`），
因此灯效/电机等控制按钮在预览页里也能正常工作。仅应在可信局域网使用。

## 2. 界面设计（Apple HIG）

后台界面遵循 Apple Human Interface Guidelines，按 **Clarity / Deference / Depth** 三原则设计：

- **系统语义色**：使用 Apple System Colors（label / secondaryLabel / separator / systemFill），
  浅色与深色两套色值；默认跟随系统外观，也可用右上角按钮在「跟随系统 → 浅色 → 深色」间循环切换，
  选择存 localStorage。
- **排版层级**：顶部 Large Title（28px / 700），分组标题（Section Header），
  统计值用 headline、说明用 footnote，层级清晰；数字用等宽数字（`tabular-nums`）。
- **iOS 控件质感**：Segmented Control（选中项带阴影）、滑块（20px 圆形拇指）、
  tinted / filled / danger 三种按钮样式、状态胶囊、带脉冲动画的追踪状态灯。
- **信息架构**：按「概览 / 智能 / 控制 / 视觉与系统」四个分组组织卡片，
  系统与版本用左右对齐的设置行（Settings Row），电量用渐变进度条。
- **克制与可访问性**：无渐变堆砌与霓虹色，仅用语义色表达状态；
  尊重 `prefers-reduced-motion`，减少动态效果；小屏单列、触摸目标 ≥ 36px。

> 界面是纯静态 HTML + 内联 CSS/JS，由 `tools/gen_admin_page.py` 转成 C 数组编进固件。
> 修改 `admin_page.html` 后必须重新运行生成脚本并编译，固件里的页面才会更新。

## 3. 为什么使用 8080

小智上游配网服务与原厂本地 OTA 使用 `:80`。为避免路由冲突，本后台使用独立端口。

## 4. 页面功能

### 设备状态

- 设备状态；
- 语音检测状态；
- IP 地址；
- 板型、硬件版本与批次标记；
- 电池电量；
- 电机双轴角度、忙闲与转速；
- 天眼状态与红灯等级；
- 摄像头当前分辨率/帧率/画质；
- 当前独占动作占用者（`action_owner`）。

### 系统与版本

- 固件版本（`3.0.0-replica`，复刻固件，区别于原厂 V2.1）；
- 硬件版本（`V3.0`）；
- 芯片型号与核心数、修订号；
- ESP-IDF SDK 版本；
- Flash 容量、PSRAM 可用量；
- 空闲堆内存与历史最小堆；
- 运行时间（uptime）；
- WiFi 信号强度（RSSI）。

版本信息在 `config.h` 中集中定义（`FW_VERSION` / `ESP550W_HW_VERSION`），
OTA 页面与后台管理页共用，避免多处硬编码不一致。

### 灯效控制

- 「自动」+ 8 种灯效按钮（关闭/常亮/闪烁/呼吸/彩虹/跑马/扫描/脉冲）；
- 「自动」恢复设备状态灯效，手动灯效常驻直至切换回自动；
- 自定义颜色与全局亮度（0~100%）；
- 动画周期实时调整（手动灯效下修改颜色/周期立即生效）；
- 页面轮询 `/api/status` 回显当前效果、颜色、周期与亮度；
- 天眼红灯三档控制（优先于手动灯效与自动灯效）。

### 云台姿态

- 水平轴；
- 垂直轴；
- 双轴；
- 目标角度；
- 方向；
- 转速；
- 急停。

### 天眼与系统

- 天眼开关；
- 实时 MJPEG 预览；
- 独立直播页；
- JPEG 快照；
- 客户端数量与推流地址；
- 设备重启；
- 重启二次确认。

天眼视频服务运行在 `:80`，管理后台运行在 `:8080`。详细说明见 [天眼 MJPEG 推流](SkyEye-Streaming)。

### 时间校准、OLED 屏幕与 Home Assistant

「视觉与系统」分组下新增三张卡片，均即时生效并掉电保存：

- **时间校准**：显示设备本地时间与对时状态；可选常用时区（UTC-12 ~ UTC+14，含半点时区）、填写 NTP 服务器（默认 `ntp.aliyun.com`）、开关「联网自动校时」，以及「立即校准」按钮；详见 `GET/POST /api/time`。
- **OLED 屏幕**：显示方向分段控件（正常 / 180° 翻转 / 左右镜像 / 上下镜像）与「无操作熄屏」滑块（`0` 秒=常亮，默认 30 秒）；详见 [OLED MOSS 界面](OLED-UI)。
- **Home Assistant**：启用开关、Broker 地址/端口、用户名/密码（留空保持不变）、Discovery 前缀、可选 Client ID；保存后显示连接状态、主题前缀、实体数量（16 个）；详见 [Home Assistant 接入](Home-Assistant)。

### 安全与配置

- 管理员口令登录/注销；
- 只读模式开关；
- 仅局域网访问开关；
- 摄像头参数配置（分辨率/帧率/画质）；
- 最近 32 条操作日志 + MCP 调用日志；
- 配置导出/导入。

## 5. 页面结构

```text
admin_page.html
      |
      | tools/gen_admin_page.py
      v
admin_page.h + admin_page.cc
      |
      v
admin_server.cc
      |
esp_http_server :8080
```

`admin_page.html` 是源文件，可以直接用浏览器打开预览。修改后必须重新生成内嵌文件。

## 6. 重新生成页面

在仓库根目录执行：

```bash
python firmware_skeleton/main/boards/esp-550w/tools/gen_admin_page.py
```

或在小智主工程内执行：

```bash
python main/boards/esp-550w/tools/gen_admin_page.py
```

## 7. 状态轮询

页面定时请求：

```text
GET /api/status
```

默认轮询间隔为 2 秒。控制接口使用 POST 和 JSON。

## 8. 安全说明（V3.0 已加强）

后台已接入鉴权与访问控制（实现见 `admin_auth.h/.cc`）：

| 能力 | 说明 |
|---|---|
| 管理员口令 | 首次启动默认 `moss-550w`，存 NVS 的是加盐 SHA256 哈希，不存明文；用 `POST /api/password` 修改 |
| 会话 token | 登录后发放 32 位十六进制 token（30 分钟滑动过期，最多 4 个会话，仅存 RAM，重启失效）；前端存 `localStorage`，请求带 `X-Auth-Token` |
| CSRF 防护 | 所有写操作必须带 `X-Requested-With: MOSS-Admin` 请求头；登录同时下发 `HttpOnly; SameSite=Strict` Cookie |
| 来源 IP 限制 | 默认只允许局域网（`10/8`、`172.16/12`、`192.168/16`、`127/8`），`lan_only` 可在 NVS 关闭（不推荐） |
| 操作日志 | 最近 32 条操作日志（IP/动作/结果）+ 最近 32 条 MCP 工具调用日志，`GET /api/logs` 查看 |
| 配置导入导出 | `GET /api/config/export` / `POST /api/config/import`，覆盖唤醒词、摄像头、电机转速、红灯等级、安全开关 |
| 只读模式 | `POST /api/security {"read_only":true}` 后所有写操作 `403`，仅查询/登录/注销可用 |

页面首次打开会提示输入管理员口令（通过 `/api/login` 换 token）；口令错误会一直重试，取消则保持未登录状态。

> 旧版"后台无鉴权，仅应在可信局域网内使用"的提示已不再成立，但仍建议保持 `lan_only=true` 并第一时间修改默认口令。

如果设备部署在不可信网络，仍建议额外增加管理端口隔离或 HTTPS 反向代理。

## 9. 常见问题

### 打不开页面

1. 确认设备已连接 WiFi；
2. 确认后台服务启动成功；
3. 尝试使用 IP 地址；
4. 检查防火墙；
5. 查看串口日志中 `:8080` 是否启动。

### 页面能打开，但状态失败

检查 `/api/status` 是否返回 JSON，以及后端是否成功读取电量、电机和天眼状态。

### 控制后状态不更新

检查前端是否重新轮询，以及控制接口是否修改了共享模块状态。

### 页面修改后没有生效

确认重新运行了生成脚本，并重新编译、烧录固件。

完整接口见 [REST API 参考](REST-API)。
