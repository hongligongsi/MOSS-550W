# 固件架构

本页说明 `esp-550w` 板型骨架的模块划分、初始化顺序和状态流。

## 1. 总体分层

```text
Application
  ├── Audio
  ├── Display
  ├── Board
  │   └── Esp550wBoard
  │       ├── I2C / OLED
  │       ├── Camera
  │       ├── PowerManager
  │       ├── StepperMotor
  │       ├── MossLedStrip
  │       ├── AdminServer
  │       └── MCP Tools
  ├── McpServer
  └── DeviceState
```

## 2. 板级主类

`Esp550wBoard` 继承小智框架 `WifiBoard`，负责把通用框架接口绑定到 550W 的具体硬件。

主要职责：

- 初始化 I2C；
- 初始化 OLED；
- 初始化摄像头；
- 初始化灯链；
- 初始化按键；
- 初始化电量检测；
- 初始化步进电机；
- 注册 MCP 工具；
- 启动 Web 后台；
- 向框架返回音频、显示、LED 和电量接口。

## 3. 初始化顺序

```text
I2C
 -> OLED
 -> Camera
 -> LED
 -> Buttons
 -> Power
 -> Motor
 -> MCP Tools
 -> Admin Server
```

原则：

- 先建立基础总线；
- 再初始化依赖总线的外设；
- 灯链尽早点亮，便于观察启动状态；
- 后台最后启动，确保状态接口可读取已初始化模块。

## 4. 步进电机模块

核心结构：

```text
StepperMotor
  ├── GPIO / 74HC595 输出
  ├── 八拍相序
  ├── esp_timer 步进节拍
  ├── 目标角度
  ├── 当前角度
  ├── 转速
  └── NVS 持久化
```

设计要点：

- 电机转动是异步过程；
- MCP 回调只更新目标状态并立即返回；
- 定时器按相序推进；
- 停止时四相清零；
- 上电后可从 NVS 恢复角度。

## 5. 灯效模块

`MossLedStrip` 继承框架 `Led` 基类，使用单例管理两条灯链。

三层优先级：

```text
天眼红灯覆盖层
  > 一次性瞬态层
  > 设备状态层
```

设备状态层根据框架状态切换颜色与动画，例如启动、配网、聆听、说话、待机和异常。

详细算法见 [WS2812 灯效状态机](WS2812-Lighting)。

## 6. 摄像头模块

`CameraOv2640` 实现框架 `Camera` 接口：

- 初始化 DVP 与 SCCB；
- 设置镜像和翻转；
- 抓取 JPEG；
- 提供视觉解释入口；
- 将拍照能力暴露给框架内置 MCP 工具。

`Explain()` 已补全：抓取一帧 JPEG → Base64 → POST 到视觉理解服务（`SetExplainUrl` 配置，支持可选 Bearer token）→ 兼容常见响应格式并返回文本答案；分辨率/帧率/画质由 `CameraConfig` 持久化并可经 `/api/camera` 调整。

## 7. 电源管理模块

`PowerManager` 负责：

- ADC 初始化；
- 电池电压采样；
- 分压还原；
- 电压到百分比映射；
- 校准系数；
- 状态查询。

电池采样必须使用 ADC1。

## 8. MCP 工具层

工具层是云端智能体控制硬件的入口：

```text
JSON-RPC / WebSocket
        |
   McpServer
        |
   ToolCallback
        |
   Board / Driver
```

设计要求：

- 工具名稳定；
- 参数 schema 清晰；
- 描述使用自然语言；
- 回调不能长时间阻塞；
- 错误通过框架返回值表达；
- 状态类工具应尽量幂等。

详见 [MCP 工具](MCP-Tools)。

## 9. Web 管理模块

`SkyEyeStreamServer` 在 `:80` 提供 MJPEG、快照和状态接口，`AdminServer` 在 `:8080` 提供独立管理服务：

```text
浏览器
  -> esp_http_server :8080
  -> REST Handler
  -> Driver / State
```

它读取与 MCP 层相同的模块状态，避免出现 Web 与智能体状态不一致。

详见 [Web 管理后台](Web-Admin)。

## 10. 状态一致性

推荐所有入口共享模块单例或公共状态接口：

- 电机角度：`StepperMotor`；
- 天眼状态：`IsSkyEyeRunning()` / `SetSkyEyeRunning()`；
- 红灯等级：`MossLedStrip::GetRedBreathLevel()`；
- 电量：`PowerManager`；
- 设备状态：框架 `Application`。

不要为 Web 和 MCP 分别维护同一硬件的独立状态。
