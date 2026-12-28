# MCP 工具

本页说明 550W 骨架中的 MCP 工具组织方式、工具清单、参数约定、错误处理、性能策略与扩展方法。

## 1. 工具总数

当前共 **39** 个工具：

- **35 个 550W 专有工具**（`mcp_tools/*.cc` 中显式注册）；
- **4 个小智框架内置工具**。

## 2. 命名规范

统一使用：

```text
self.<模块>.<功能>
```

要求：

- 全小写（模块名沿用上游历史命名除外，如 `self.SkyEye.*` / `self.LocalOTA.*` / `self.SysKeyManager.*`）；
- 使用下划线分隔单词；
- 名称稳定，不随意重命名；
- 描述使用自然语言，并说明异步行为、边界与操作建议；
- 参数尽量少且语义明确，整数参数在 schema 中声明范围。

## 3. 专有工具清单（35 个）

### 姿态控制：15 个

位于 `mcp_tools/mcp_stepper.cc`：

| 工具名 | 参数 | 说明 |
|---|---|---|
| `self.motion.get_both_angles` | 无 | 读取当前水平/垂直角度 |
| `self.motion.rotate_horizontal` | `angle` 1-360，`direction` -1/1 | 水平旋转（异步启动；-1 向右、1 向左） |
| `self.motion.rotate_vertical` | `angle` 1-360，`direction` -1/1 | 垂直旋转（异步启动；-1 向下、1 向上） |
| `self.motion.rotate_both` | `horizontal_angle`、`vertical_angle` 1-360 | 双轴按各自角度同时启动 |
| `self.motion.stop` | 无 | 立即停止双轴（幂等） |
| `self.motion.save_current_as_reset` | 无 | 保存当前位置为复位基准点 |
| `self.motion.save_current_as_wake` | 无 | 保存当前位置为唤醒姿态（唤醒词命中时云台自动转回；开机默认 0 度） |
| `self.motion.go_to_reset` | 无 | 旋转回已保存的复位基准点 |
| `self.motion.set_speed_both` | `rpm` 0-15 | 设置双轴转速（0 按最低 1 RPM 执行） |
| `self.motion.get_status` | 无 | 双轴忙闲、当前角度、转速、复位基准 |
| `self.motion.save_preset` | `name`（1-15 字节） | 保存/覆盖姿态预设（最多 8 个，NVS 持久化） |
| `self.motion.list_presets` | 无 | 返回全部预设 JSON |
| `self.motion.apply_preset` | `name` | 旋转到预设角度；已在目标附近时直接提示无需移动 |
| `self.motion.delete_preset` | `name` | 删除指定预设 |
| `self.motion.set_align_threshold` | `threshold_x100` 5-200 | 双轴对准自动停转阈值（×100，默认 25 = 0.25°），对准后该轴停转断电（v3.2.0） |

并发与稳定性要点：

- 水平/垂直轴各自拥有独立 `esp_timer`，忙闲判断按轴进行（`IsAxisBusy`），不同轴可并发控制；
- 双轴旋转使用 `StepperMotor::RotateDual` 原子启动，任一轴失败会回滚两轴，避免“只转一半”；
- 重复调用 `stop` 或应用已在目标附近的预设不会产生异常副作用。

### 天眼与视觉：6 个

位于 `mcp_tools/mcp_skyeye.cc`：

| 工具名 | 参数 | 说明 |
|---|---|---|
| `self.SkyEye.start` | 无 | 启动 MJPEG 推流，联动红灯常亮；失败返回具体原因与建议 |
| `self.SkyEye.stop` | 无 | 停止推流；有网页正在观看时返回 `[E_BUSY]` 提示先关闭页面 |
| `self.SkyEye.get_status` | 无 | 查询运行状态与客户端数量（停止时返回普通文本，不算错误） |
| `self.SkyEye.get_ip` | 无 | 获取推流地址；未运行时返回 `[E_NOT_RUNNING]` + 启动引导 |
| `self.vision.track_person` | `action` 0/1，`kp_x100` 10-500，`ki_x100`/`kd_x100` 0-500，`tilt` 0/1 | 开启/关闭人形追踪；闭环 PID 增益与垂直轴跟随可调 |
| `self.SkyEye.set_quality` | `preset` 字符串：`fast`/`smooth`/`follow`/`hd`/`ultra`（也接受中文名） | 切换天眼五档清晰度，立即生效并保存（v3.2.0） |

天眼启停带 300ms 防抖（`mcp_logic::Cooldown`），避免客户端或模型高频重复切换造成摄像头/端口抖动。

### 本地 OTA：3 个

位于 `mcp_tools/mcp_local_ota.cc`：

| 工具名 | 参数 | 说明 |
|---|---|---|
| `self.LocalOTA.start` | `confirm="确认"` | 二次确认后启动 OTA 网页服务；若天眼运行会先自动关闭天眼释放 80 端口 |
| `self.LocalOTA.stop` | 无 | 关闭 OTA 服务并释放独占锁；若正在上传会先 abort |
| `self.LocalOTA.rollback` | `confirm="确认"` | 仅当运行固件处于 `PENDING_VERIFY` 时回滚并重启 |

上传校验、进度展示与失败回滚见 [REST API 参考](REST-API)。

### 激活管理：2 个

位于 `mcp_tools/mcp_syskey.cc`：

- `self.SysKeyManager.check_device_activation`：查询激活状态与体验次数；
- `self.SysKeyManager.activate_device`：提交 6 位激活码，设备向服务端校验（含 `board_marker` 硬件批次前置校验与体验次数扣减）。

只实现客户端提交流程，不包含授权绕过。HMAC 签名 key 不硬编码在仓库中，合法授权方可通过 NVS
`sys_activation/hmac_secret` 或编译宏 `SYSKEY_HMAC_SECRET` 注入；未配置时返回 `[E_NOT_READY]` 并说明配置方式。

### 其他：3 个

位于 `mcp_tools/mcp_motion.cc`：

- `self.system.announce_time`：播报本地时间；设备未完成 NTP 对时时返回 `[E_NOT_READY]` 提示；
- `self.system.verifyUserPwd`：SHA256 + NVS 口令校验（恒定时间比较），错误时返回 `[E_AUTH_FAILED]` 与口令提示；
- `self.system.set_wake_word`：修改唤醒词（`pinyin`、`display`、`threshold` 1-99）。

### 设备总开关与人脸跟随：6 个

位于 `mcp_tools/mcp_device.cc`（v3.2.0 新增）：

| 工具名 | 参数 | 说明 |
|---|---|---|
| `self.device.set_av` | `on` 0/1 | 屏幕 + 灯光总开关：关闭本机 OLED 与全部灯链，重启保持，不影响智能家居灯 |
| `self.FaceFollow.start` | 无 | 启动人脸跟随服务（TCP 18180），与天眼/追踪/OTA 互斥 |
| `self.FaceFollow.stop` | 无 | 停止人脸跟随服务 |
| `self.FaceFollow.get_status` | 无 | 运行/连接/锁脸状态与当前参数 |
| `self.FaceFollow.set_params` | Kp/Ki/Kd/死区/限速/转角/软限位/丢脸帧/预览帧率/垂直/镜像 | 全量写入并保存跟随参数（NVS `moss_face`） |
| `self.FaceFollow.reset_params` | 无 | 恢复默认跟随参数并保存 |

## 4. 框架内置工具（4 个）

由 `McpServer::AddCommonTools()` 注册，不要在板型中重复注册同名工具：

- `self.audio_speaker.set_volume`
- `self.screen.set_brightness`
- `self.screen.set_theme`
- `self.camera.take_photo`

## 5. 工具注册结构

典型结构：

```cpp
McpServer::GetInstance().AddTool(
    "self.module.action",
    "面向模型的自然语言描述",
    PropertyList{
        Property("param", kPropertyTypeInteger, default, min, max)
    },
    [](const PropertyList& properties) -> ToolResult {
        // 参数校验（mcp_logic）
        // 调用驱动
        // 返回结果或 mcp_err::WithHint(...)
    }
);
```

## 6. 回调设计原则

### 不长时间阻塞

旋转与推流等耗时操作必须异步启动并立即返回状态说明，实际执行交给 `esp_timer` / FreeRTOS 任务。

### 明确参数边界

角度、速度、方向、阈值等必须同时在 `Property` schema 与运行时通过 `mcp_logic.h` 校验；schema 边界只是给模型的提示，运行时仍要做兜底。

### 保持幂等

重复调用 `stop`、查询状态、设置相同灯效、关闭未运行的服务，不应产生异常的硬件副作用；可返回说明性文本。

### 错误可解释 + 操作引导

所有失败返回 `[E_XXX] 原因（建议：下一步操作）`，例如：

```text
[E_MOTOR_BUSY] 有电机正忙，请稍后再试（建议：可调用 self.motion.get_status 查看双轴状态，或 self.motion.stop 停止）
[E_CONFLICT] 天眼启动失败：推流服务启动失败（80 端口可能被配网/HTTP 服务占用）（建议：请确认摄像头正常；若本地 OTA 正在运行，请先调用 self.LocalOTA.stop）
```

## 7. 状态共享

Web 后台和 MCP 工具必须操作同一个模块状态：

| 状态 | 公共入口 |
|---|---|
| 电机角度/忙闲/预设 | `StepperMotor` |
| 天眼 | `IsSkyEyeRunning()` / `SetSkyEyeRunning()` / `GetSkyEyeLastError()` |
| 红灯等级 | `MossLedStrip` |
| 电量 | `PowerManager` |
| 设备状态 | `Application` |
| 独占动作持有者 | `ActionGuard::Owner()` |

## 8. 新增工具步骤

1. 在对应 `mcp_tools` 模块中新增工具；
2. 使用稳定名称和清晰描述；
3. 用 `Property` 声明参数 schema，运行时用 `mcp_logic` 再校验；
4. 在回调中调用公共驱动接口，避免阻塞；
5. 失败统一 `mcp_err::WithHint(...)`，并调用 `McpLogCall(tool, detail, ok, ms)`；
6. 更新本页工具清单与 `tests/test_mcp_integration.py` 的预期工具集合；
7. 如涉及 Web 控制，更新 REST API；
8. 运行 `tests/run_host_tests.ps1` 并重新编译验证工具出现在智能体列表。

## 9. 错误码与日志

### 统一错误码

定义见 `mcp_tools/mcp_error.h`：

| 错误码 | 含义 | 默认引导方向 |
|---|---|---|
| `[E_INVALID_PARAM]` | 参数越界或格式错误 | 检查参数范围 |
| `[E_MOTOR_BUSY]` | 目标电机轴正忙 | 等待完成或先 `self.motion.stop` |
| `[E_BUSY]` | 其他独占动作/防抖进行中 | 稍后重试或停止占用服务 |
| `[E_CONFLICT]` | 端口/摄像头/动作互斥冲突 | 检查天眼/OTA/摄像头占用 |
| `[E_AUTH_FAILED]` | 口令、激活码或批次校验失败 | 重新确认身份或激活码 |
| `[E_NOT_RUNNING]` | 目标服务未运行 | 先调用对应 `start` |
| `[E_NOT_FOUND]` | 预设/配置项不存在 | 先 `list_presets` 或查询状态 |
| `[E_NOT_READY]` | 时间/签名 key/配置未就绪 | 等待网络或补全配置 |
| `[E_INTERNAL]` | 内部启动/保存/通信失败 | 查看设备日志或稍后重试 |

### 动作互斥

`ActionGuard` 单例（`action_guard.h/.cc`）用 `"skyeye"` / `"local_ota"` 两个 owner 串行化长时独占动作；
当前持有者可通过 `/api/status` 的 `action_owner` 查看。

### 结构化工具调用日志

`mcp_log.cc` 维护 32 条环形缓冲，每条记录：

```json
{"t": 12345, "tool": "self.motion.rotate_horizontal", "detail": "angle=30 dir=1 ok", "ok": true, "ms": 0}
```

通过 `GET /api/logs` 的 `mcp` 字段查看；`ok=false` 可用于快速定位失败工具，`ms` 用于发现慢调用。

## 10. V3.1 MCP 优化说明与使用指南

### 本次变更

- 新增 `mcp_logic.h`：集中管理角度/转速/方向/预设名/唤醒阈值/追踪参数校验、文本 Trim、二次确认词判断、调用冷却器；
- 新增 `mcp_err::WithHint` 与 `DefaultHint`：错误信息统一带“建议”，模型能据此自动纠正下一步；
- 修复/增强姿态控制：
  - 新增 `self.motion.stop` 与 `self.motion.go_to_reset`；
  - 修复 `rotate_both` 先启动水平轴后被全局忙判断拒绝垂直轴的问题，新增 `RotateDual` 原子双轴启动；
  - 忙闲判断细化为按轴（水平/垂直可并发），`get_status` 增加复位基准；
  - 修复 `SaveAsWake(Axis::Both)` 仅保存水平轴的问题；
  - `apply_preset` 区分“预设不存在 / 电机忙 / 已在目标附近 / 启动失败”，不再统一误报 `[E_NOT_FOUND]`；
  - 预设名称统一 Trim 并拒绝控制字符；
  - 旋转类工具返回值改为“已启动”，与异步行为一致。
- 天眼工具：增加最近失败原因 `GetSkyEyeLastError()`，启动/停止错误可定位到摄像头未初始化、端口占用、仍有客户端观看或独占动作冲突；增加 300ms 防抖；
- 本地 OTA：二次确认词支持前后空白，`start` 按描述先自动关闭天眼，若有观看客户端则拒绝并给出引导；
- 唤醒词/时间/口令：`threshold` 增加 1-99 schema 与运行时校验；未对时返回 `[E_NOT_READY]`；口令比较改为恒定时间；
- 激活工具：错误统一 `[E_XXX]`，增加调用日志；签名 key 支持 NVS/编译宏注入，不再保留 TODO 占位；
- 工具日志：新增 `ok`、`ms` 字段，保留原有 `t/tool/detail` 兼容性；
- 测试：`tests/test_logic.cpp` 新增 MCP 逻辑单测；新增 `tests/test_mcp_integration.py` 做工具清单/边界/错误引导/关键修复的集成契约校验，并接入本机脚本与 CI。

### 使用指南（示例）

```text
# 查询状态
self.motion.get_status

# 双轴同时旋转
self.motion.rotate_both {"horizontal_angle": 30, "vertical_angle": 15}

# 中途停止
self.motion.stop

# 保存/应用/删除预设
self.motion.save_preset {"name": "home"}
self.motion.apply_preset {"name": "home"}
self.motion.delete_preset {"name": "home"}

# 天眼
self.SkyEye.start
self.SkyEye.get_ip
self.SkyEye.stop

# 人形追踪
self.vision.track_person {"action": 1, "kp_x100": 150, "ki_x100": 15, "kd_x100": 12, "tilt": 1}
self.vision.track_person {"action": 0}

# 本地 OTA（必须二次确认）
self.LocalOTA.start {"confirm": "确认"}
self.LocalOTA.stop
self.LocalOTA.rollback {"confirm": "确认"}
```

### 边界与兼容性说明

- 返回体保持纯文本 `[E_XXX] ...` 形式，兼容小智上游 `ToolResult`（`expected<ReturnValue, string>`）以及旧版字符串返回签名；错误时不会让云端误判设备不可用；
- 所有新增工具仍在现有 `self.<模块>.<功能>` 命名空间内，不改变既有工具名与调用方式；
- 工具清单与框架内置工具不冲突；`tests/test_mcp_integration.py` 会拦截重复注册或意外改名；
- 真机效果（如电机方向、天眼端口占用、NVS 预设写入）仍需在 V3.0 实物板上验证。
