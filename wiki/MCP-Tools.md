# MCP 工具

本页说明 550W 骨架中的 MCP 工具组织方式、命名规范和扩展方法。

## 1. 工具总数

当前共 29 个工具：

- 25 个 550W 专有工具；
- 4 个小智框架内置工具。

## 2. 命名规范

统一使用：

```text
self.<模块>.<功能>
```

要求：

- 全小写；
- 使用下划线分隔单词；
- 名称稳定，不随意重命名；
- 描述使用自然语言；
- 参数尽量少且语义明确。

## 3. 专有工具清单

### 姿态控制：12 个

位于：

```text
mcp_tools/mcp_stepper.cc
```

功能包括：

- 水平轴旋转；
- 垂直轴旋转；
- 双轴旋转；
- 停止；
- 保存复位/唤醒基准；
- 设置转速；
- 查询角度与双轴占用状态；
- 姿态预设（保存/列出/应用/删除，最多 8 个）。

### 天眼与视觉：5 个

位于：

```text
mcp_tools/mcp_skyeye.cc
```

功能包括：

- 启动天眼；
- 停止天眼；
- 查询状态；
- 获取推流地址；
- 开启/关闭人形追踪。

天眼启动与停止会联动 WS2812 红灯。

### 本地 OTA：3 个

位于：

```text
mcp_tools/mcp_local_ota.cc
```

功能包括：

- 开启本地 OTA 服务（网页托管）；
- 关闭本地 OTA 服务；
- 回滚待确认固件（`PENDING_VERIFY`）。

上传校验、进度展示与失败回滚见 [REST API 参考](REST-API)。

### 激活管理：2 个

位于：

```text
mcp_tools/mcp_syskey.cc
```

功能包括：

- 查询激活状态；
- 提交激活码。

只实现客户端提交与服务端校验流程，不包含授权绕过。

### 其他：3 个

位于：

```text
mcp_tools/mcp_motion.cc
```

功能包括：

- 播报时间；
- 口令校验；
- 修改唤醒词。

## 4. 框架内置工具

由 `McpServer::AddCommonTools()` 注册：

- `self.audio_speaker.set_volume`
- `self.screen.set_brightness`
- `self.screen.set_theme`
- `self.camera.take_photo`

不要在板型中重复注册同名工具。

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
        // 参数校验
        // 调用驱动
        // 返回结果
    }
);
```

## 6. 回调设计原则

### 不长时间阻塞

错误：

```cpp
// 在回调中等待电机转 10 秒
```

正确：

```cpp
// 更新目标角度，由定时器异步执行
motor.RotateTo(angle, speed);
return true;
```

### 明确参数边界

角度、速度、方向、颜色等参数必须设置合理范围。

### 保持幂等

重复调用停止、查询状态、设置相同灯效，不应产生异常副作用。

### 错误可解释

不要只返回失败，应通过框架错误信息说明原因，例如：

- 参数超出范围；
- 电机正在运动；
- 摄像头未初始化；
- 天眼已经启动；
- 设备处于不允许操作的状态。

## 7. 状态共享

Web 后台和 MCP 工具必须操作同一个模块状态：

| 状态 | 公共入口 |
|---|---|
| 电机角度 | `StepperMotor` |
| 天眼 | `IsSkyEyeRunning()` / `SetSkyEyeRunning()` |
| 红灯等级 | `MossLedStrip` |
| 电量 | `PowerManager` |
| 设备状态 | `Application` |

## 8. 新增工具步骤

1. 在对应 `mcp_tools` 模块中新增工具；
2. 使用稳定名称和清晰描述；
3. 定义参数 schema；
4. 在回调中调用公共驱动接口；
5. 增加状态或错误处理；
6. 更新本页工具清单；
7. 如涉及 Web 控制，更新 REST API；
8. 重新编译并验证工具是否出现在智能体列表。

## 9. V3.0 补充工具与约定

### 新增姿态预设与状态工具（`mcp_stepper.cc`）

| 工具名 | 参数 | 说明 |
|---|---|---|
| `self.motion.get_status` | 无 | 双轴忙闲、当前角度、转速 |
| `self.motion.save_preset` | `name`（1-15 字符） | 保存当前姿态为预设（最多 8 个，存 NVS `moss_motor/preset_*`） |
| `self.motion.list_presets` | 无 | 列出全部预设（JSON） |
| `self.motion.apply_preset` | `name` | 旋转到预设角度（按角度差直接换算步数，双轴可同时启动） |
| `self.motion.delete_preset` | `name` | 删除预设 |

### 新增 OTA 回滚工具（`mcp_local_ota.cc`）

| 工具名 | 参数 | 说明 |
|---|---|---|
| `self.LocalOTA.rollback` | `confirm="确认"` | 仅当运行固件处于 `PENDING_VERIFY` 时可用，回滚并重启 |

### 统一错误码

所有失败返回以 `[E_XXX]` 开头（定义见 `mcp_tools/mcp_error.h`）：`[E_INVALID_PARAM]`、`[E_MOTOR_BUSY]`、
`[E_BUSY]`、`[E_CONFLICT]`、`[E_AUTH_FAILED]`、`[E_NOT_RUNNING]`、`[E_NOT_FOUND]`、`[E_INTERNAL]`。

### 动作互斥

`ActionGuard` 单例（`action_guard.h/.cc`）用 `"skyeye"` / `"local_ota"` 两个 owner 串行化长时独占动作；
状态可通过 `/api/status` 的 `action_owner` 字段查看。

### 工具调用日志

关键工具调用后记录到 `mcp_log.cc` 的 32 条环形缓冲（时间戳/工具名/摘要），通过 `GET /api/logs` 的
`mcp` 字段查看。
