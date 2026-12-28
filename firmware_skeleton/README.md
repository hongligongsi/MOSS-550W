# 流浪地球 550W (MOSS) · 可编译固件骨架

> 基于小智 AI 开源框架 `78/xiaozhi-esp32` 的 `esp-550w` 板型骨架
> 生成日期：2026-12-14　｜　用途：学习交流 / 复刻调试
> 协议：本骨架原创代码 **MIT**；MOSS 官方资料仍受其原始条款约束，详见根目录 `THIRD_PARTY_NOTICES.md`

---

## 这是什么（先说清楚）

这是**能编译、能烧录、能在真板上跑起来**的板级代码骨架，但不是作者原厂固件的完整源码：

| 层面 | 来源 | 状态 |
|------|------|------|
| 框架与基类 | 小智 `xiaozhi-esp32`（MIT/开源） | 用上游真实 API |
| GPIO 引脚映射 | 官方原理图 + V2.1 固件反编译双重验证 | 准确可用 |
| 步进电机驱动 | 反编译 `FUN_4201d838(5,3,4)` 等还原 | 可运行 |
| 双灯链 WS2812 灯效 | 反编译 `FUN_4201b418` 红灯等级 + 上游 `Led` 基类 | 可运行 |
| 天眼 MJPEG 推流 | `SkyEyeStreamServer` + OV2640 JPEG 直出 | 可运行（待真机验证） |
| 39 个 MCP 工具 | 反编译字符串 + 伪代码还原注册框架 | 35 个专有已注册（含扩展）+ 4 个框架内置，无占位回调 |
| 本地 OTA 与 Web 安全 | 镜像头/版本/大小/SHA256 校验、回滚、口令/会话/CSRF/局域网限制 | 已实现（待真机验证） |
| MOSS 人格 / 激活码 | 小智云端 / 作者私有 | **不在本地，无法还原** |

反编译产物出处：`550W固件V2.1完整反编译报告.md`、`550W电路原理图分析.md`。

---

## 目录结构

```
firmware_skeleton/
├── README.md                        ← 本文件
├── INTEGRATION.md                   ← ★ 如何接入小智主工程 + 编译烧录
├── .clang-tidy                      ← 静态分析配置
├── tests/                           ← 主机单元测试与静态边界检查
├── tools/                           ← 配置校验 / 警告门禁 / 页面生成
├── patches/                         ← 上游唤醒词运行时补丁
└── main/boards/esp-550w/
    ├── config.h                     ← 全部 GPIO 映射（双证据）与 OTA/安全常量
    ├── config.json                  ← 板型标识 esp-550w
    ├── config_validate.h            ← 板级配置运行时校验
    ├── esp_550w_board.h/.cc         ← 板级主类（继承 WifiBoard）
    ├── stepper_motor.h/.cc          ← 74HC595 双步进电机驱动（异步 + 预设）
    ├── motor_logic.h                ← 角度/步数/转速纯逻辑
    ├── power_manager.h/.cc          ← ADC1-CH7 电量检测
    ├── camera_ov2640.h/.cc          ← OV2640 摄像头（Camera 基类实现 + 云端解释）
    ├── camera_config.h/.cc          ← 摄像头参数 NVS 持久化
    ├── camera_limits.h              ← 分辨率/帧率/画质约束
    ├── ws2812_led.h/.cc             ← 双灯链灯效状态机（含天眼红灯覆盖层）
    ├── skyeye_stream.h/.cc          ← ★ 天眼 MJPEG 推流（HTTP :80 + 快照 + 状态）
    ├── admin_server.h/.cc           ← 设备端后台管理（HTTP :8080 + REST）
    ├── admin_auth.h/.cc             ← 管理员口令/会话/CSRF/日志
    ├── admin_page.html              ← 管理界面源码（浏览器可直接预览）
    ├── admin_page.h/.cc             ← 由 HTML 自动生成的内嵌页面
    ├── action_guard.h/.cc           ← 长时动作互斥（天眼/OTA）
    ├── board_info.h/.cc             ← 硬件版本与批次标记检测
    ├── mcp_log.h/.cc                ← MCP 工具调用日志（32 条环形）
    ├── net_lan.h                    ← 局域网来源 IP 判断
    ├── ota_logic.h                  ← OTA 镜像头/版本/容量纯逻辑
    ├── person_*.h/.cc, gimbal_pid.* ← 人形检测/跟踪/PID
    ├── wake_word_config.h/.cc       ← 自定义唤醒词配置
    └── mcp_tools/
        ├── mcp_error.h              ← 统一错误码格式
        ├── mcp_stepper.*            ← 姿态控制 12 工具（含状态与预设）
        ├── mcp_skyeye.*             ← 天眼与视觉 5 工具
        ├── mcp_local_ota.*          ← 本地 OTA 3 工具（含回滚）
        ├── mcp_syskey.*             ← 激活管理 2 工具
        └── mcp_motion.*             ← 其他 3 工具
```

---

## 快速开始

1. **读 `INTEGRATION.md`** —— 里面有接入主工程、改 Kconfig/CMakeLists、编译烧录的完整步骤。
2. 把 `main/boards/esp-550w/` 整个拷进 `xiaozhi-esp32/main/boards/`。
3. 按 `INTEGRATION.md` 改 3 处配置，然后 `python scripts/build.py esp-550w`。

前置：ESP-IDF **v6.0.1+**（上游已不支持 IDF 5.x）、ESP32-S3 目标板。

---

## 关键设计说明

### 0. 39 个工具是怎么来的
反编译报告显示原厂固件共 21 个 MCP 工具。本骨架在复刻其能力的基础上做了扩展：
- **35 个 550W 专有工具**：在 `mcp_tools/` 下用 `AddTool` 显式注册
  （姿态 15 + 天眼/视觉 6 + 本地 OTA 3 + 激活 2 + 其他 3 + 设备总开关与人脸跟随 6）；
- **4 个框架内置工具**：`self.audio_speaker.set_volume`、`self.screen.set_brightness`、
  `self.screen.set_theme`、`self.camera.take_photo`，由框架的 `McpServer::AddCommonTools()`
  自动注册，不需要（也不应该）在板型里重复写。
合计 39 个；新增姿态预设/状态查询/停止/回零、OTA 回滚、人形追踪、唤醒词修改、人脸跟随、
天眼五档清晰度、屏幕+灯光总开关、对准停转阈值等工具。

### 1. 为什么引脚可信
`config.h` 每个引脚都有两个独立来源互证：
- 原理图 `SCH_550W_2025-09-08.pdf` 的逐行读取（见 `550W电路原理图分析.md`）；
- V2.1 固件 Ghidra 反编译的函数实参（如 `FUN_4201d838(5,3,4)` 证实 HC595 三脚）。

### 2. 为什么电量用 ADC1 而不是 ADC2
`VBAT_ADC = GPIO8 = ADC1-CH7`。原理图红字注明 **ADC2 与 WiFi 不能同时使用**，
若改到 ADC2，开 WiFi 后读数失效。这是复刻高频坑。

### 3. 为什么电机只要 3 根 GPIO
`74HC595D` 串转并：3 根线串行移入 8 位 → 并行输出 → 两片 ULN2003 各驱动一组
24BYJ48 四相绕组。反编译 `stopMotor` 里循环 4 次 `gpio_set_level(...,0)` 正是四相清零。

### 4. MCP 工具命名规则
严格用框架规范 `self.<模块>.<功能>`（全小写）。工具描述写成自然语言给大模型看。
回调**禁止长时间阻塞**（会拖垮协议收包）——所以电机旋转这类耗时操作，
用 `esp_timer` 异步驱动（见 `stepper_motor.cc` 的 `OnStepTimer`）。

### 5. WS2812 灯效状态机（本次补全）

`ws2812_led.*` 用框架的 `Led` 基类替换了原 `SingleLed` 占位，驱动**两组独立灯链**
（主 GPIO48×4、子 GPIO7×2），三层优先级从高到低：

| 层 | 触发 | 效果 |
|----|------|------|
| 覆盖层 | `SetRedBreathLevel(0/1/2)` | 天眼红灯：关 / 呼吸 / 常亮 |
| 瞬态层 | `Pulse()` / `PlayEffect()` | 电机转动等一次性反馈、彩虹流水 |
| 状态层 | 框架 `OnStateChanged()` | 启动蓝闪、配网蓝慢闪、聆听红、说话绿、待机青呼吸 |

**反编译实证**：`FUN_4201b418` 就是原厂的 `setRedBreathLevel`——`level=0` 调
`FUN_4201b108(1000)` 渐灭，`level=1` 红色亮度 100 呼吸，`level=2` 红色 0xFF0000
常亮；越界打日志 `"Unknown RedBreathLevel: %d"`。天眼推流成功路径调 `(...,2)`，
失败/停止调 `(...,0)`——即"摄像头工作时红灯亮"的隐私提示，本骨架已逐点还原，
并在 `mcp_skyeye.cc` 里联动。设备处于启动/配网/升级/激活时忽略覆盖，也与
原厂 `Device state LED effects...` 互斥日志一致。

动画用 50Hz `esp_timer` 统一算帧（支持常亮/闪烁/呼吸/彩虹/跑马/来回扫描），
`mutex` 保护状态；`led_strip_refresh` 失败不 panic，下一帧自然重试。

### 6. 设备端后台管理界面（本次新增）

固件内置一个**独立于原厂**的管理后台，浏览器直接访问：

```
http://moss-admin.local      （mDNS，端口 8080）
http://<设备IP>:8080         （无 mDNS 时直接用 IP）
```

为什么用 8080：原厂 :80 端口已被小智配网 portal（`/scan` `/submit` `/reboot`）
和本地 OTA（`/Now`）占用，管理后台走独立端口互不干扰。

| 页面/接口 | 功能 |
|-----------|------|
| `GET /` | 内嵌单页界面：登录 / 状态仪表盘 / 灯效 / 云台 / 天眼 / 摄像头 / 安全 / 日志 / 重启 |
| `GET /api/status` | 设备状态、语音检测、电量、IP、电机角度与忙闲、天眼、客户端数、推流 URL、红灯等级、`action_owner` 等 |
| `POST /api/login` / `/api/logout` | 管理员口令登录换取会话 token / 注销 |
| `GET /api/wakeword` / `POST /api/wakeword` | 读取/修改唤醒词 |
| `POST /api/led` | 灯效切换（off/solid/blink/breath/rainbow/chase/knightrider/pulse） |
| `POST /api/led/red` | 天眼红灯等级 0/1/2（对应反编译 `FUN_4201b418`） |
| `POST /api/motor` / `/api/motor/stop` | 云台旋转 / 停止 |
| `POST /api/skyeye` | 天眼开关（与 MCP 工具共享状态，联动红灯） |
| `GET /api/camera` / `POST /api/camera` | 读取/修改摄像头分辨率、帧率、画质 |
| `GET /api/security` / `POST /api/security` | 读取/修改只读模式与仅局域网开关 |
| `POST /api/password` | 修改管理员口令（加盐 SHA256 存 NVS） |
| `GET /api/logs` | 最近 32 条后台操作日志 + MCP 调用日志 |
| `GET /api/config/export` / `POST /api/config/import` | 导出/导入可持久化配置 |
| `POST /api/reboot` | 重启设备（前端二次确认） |

所有接口除 `GET /` 与 `OPTIONS` 外都需要登录会话（`X-Auth-Token` 或 `moss_token` Cookie），
写操作还要求 `X-Requested-With: MOSS-Admin`；默认开启 `lan_only`，并支持只读模式。

界面源码是 `admin_page.html`（可直接用浏览器打开看效果），改完执行
`python tools/gen_admin_page.py` 重新生成 `admin_page.h/.cc` 即可编进固件。

### 7. 天眼 MJPEG 推流（本次补全）

`skyeye_stream.*` 实现独立视频服务，默认监听 `:80`：

| 地址 | 功能 |
|------|------|
| `http://moss-admin.local/` | 简易直播观看页 |
| `http://moss-admin.local/stream` | `multipart/x-mixed-replace` MJPEG 视频流 |
| `http://moss-admin.local/snapshot` | 当前 JPEG 快照 |
| `http://moss-admin.local/status` | 推流状态 JSON |

实现要点：

- OV2640 直出 JPEG，默认约 10fps；
- `GetJpegFrame()` 复制 JPEG 后立即归还 `camera_fb_t`，避免推流占用 PSRAM；
- 最多 2 个视频客户端，超出返回 503；
- MCP、Web 后台和红灯状态共享同一服务单例；
- 启动成功红灯常亮，停止或启动失败红灯熄灭；
- 本地 OTA 启动前自动停止天眼；
- 80 端口被配网服务占用时启动失败，不会出现“状态已运行但无画面”。

### 8. 激活的法律边界
`mcp_syskey.cc` 只实现"把用户激活码提交服务端校验"的客户端骨架，**不含任何
challenge 伪造 / HMAC 密钥提取 / 绕过逻辑**。激活码须从作者官方交流群合法获取。
完整原理见反编译报告第 6 章。

---

## 实现状态与边界

已补全：
- `camera_ov2640.cc::Explain()` —— 视觉解释云端 POST（Base64 + 响应兼容）；
- `mcp_local_ota.cc` —— 本地 OTA 网页托管、镜像校验、进度与回滚；
- `ws2812_led.*` —— 双灯链灯效状态机与天眼红灯联动；
- `skyeye_stream.*` —— 天眼 MJPEG 推流、快照与状态接口；
- `mcp_stepper.cc` / `mcp_skyeye.cc` / `mcp_motion.cc` —— 全部工具回调、统一错误码与调用日志；
- `admin_auth.*` / `admin_server.cc` —— 口令、会话、CSRF、来源 IP 限制、只读模式、日志与配置导入导出。

仍属边界的部分：
- `mcp_syskey.cc` —— 官方激活服务端交互仅实现客户端提交，不包含授权绕过；
- MOSS 人设与云端交互 —— 由小智云端智能体提供，不在固件内。

---

## 免责声明

本项目致敬《流浪地球》，仅供个人学习交流。原项目协议 CC BY-NC-ND 3.0：
禁止商用与演绎，须完整保留原作者署名。本骨架是独立学习实现，
不复制作者原厂固件的闭源部分，不提供激活绕过。
