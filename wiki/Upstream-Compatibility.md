# 多上游版本兼容说明

本仓库只提供**板型目录** `firmware_skeleton/main/boards/esp-550w`，需要合入上游
[xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) 才能编译。上游接口变动频繁，
本页记录当前适配基线、易变点与回落策略（对应 Roadmap 第六阶段「增加多上游版本兼容说明」）。

## 1. 验证基线

| 项 | 基线 | 说明 |
|---|---|---|
| ESP-IDF | **v6.0.1+**（开发机验证过 v6.1.1） | 用到 `std::expected`（C++23）与 IDF v6 组件拆分 |
| 上游 | `78/xiaozhi-esp32` `main` 分支 | 板级接口以该分支当前实现为准 |
| 目标芯片 | `esp32s3`（N16R8） | `idf.py set-target esp32s3` |
| 依赖 | espressif/cjson、esp32-camera、led_strip、mdns、esp_http_server/client、esp_timer、esp_ota_ops | 已在 `main/idf_component.yml` / `main/CMakeLists.txt` 补齐 |

## 2. 已知易变接口与适配要点

| 上游接口 | 变化点 | 本板型处理 |
|---|---|---|
| `ToolResult` | 下游版本返回 `std::string` 或 `std::expected<std::string, std::string>` | 所有 MCP 回调统一用 `-> ToolResult` 并直接 `return std::string(...)`（v6 兼容） |
| `Property` 构造 | 不同版本参数个数/重载不同 | 只使用上游 `PropertyList` 现有写法：`Property(name, type, default)` 或 `Property(name, type, default, min, max)` |
| 板级 `Led` 基类头路径 | 部分版本在 `led/led.h`，旧版在 `led.h` | 使用 `#include "led/led.h"`（新路径） |
| `esp_ota_ops` 头文件 | v6 移除了 `<esp_ota.h>` 聚合头 | 只包含 `<esp_ota_ops.h>` |
| `mdns` 组件 | IDF v6 起不再是内置组件 | `idf_component.yml` 声明 `espressif/mdns`，代码引用 `espressif__mdns` |
| `cJSON` 组件 | IDF v6 改为托管组件 `espressif__cjson` | `CMakeLists.txt` 的 `PRIV_REQUIRES` 写 `espressif__cjson` |
| `esp_netif` / Wi-Fi 初始化 | 上游 `Application` 已完成 | 本板型不再重复初始化，只读取默认 `esp_netif` 获取 IP |
| 显示初始化 | 上游 `OledDisplay` 接管 LVGL | 板型只提供 I2C 总线与面板参数，不直接刷屏 |

## 3. 合入步骤（同样适用于 CI）

1. 拷贝目录：`cp -r firmware_skeleton/main/boards/esp-550w <upstream>/main/boards/`
2. `main/Kconfig.projbuild` 的板型 `choice` 中加入：

   ```kconfig
   config BOARD_TYPE_ESP_550W
       bool "ESP 550W (MOSS) replica board"
   ```

3. `main/CMakeLists.txt` 中在 `CONFIG_BOARD_TYPE_ESP_550W` 分支追加：
   - `boards/esp-550w/*.cc`、`boards/esp-550w/mcp_tools/*.cc` 到 `SRCS`
   - `boards/esp-550w` 到 include 路径
   - 依赖组件（见上表）：`esp_http_server`、`esp_http_client`、`esp_timer`、
     `espressif__cjson`、`espressif__esp32-camera`、`espressif__led_strip`、`espressif__mdns`
4. 在 `main/idf_component.yml` 中添加 `espressif/mdns: { version: '*', rules: [{if: 'target in [esp32s3]'}] }`
5. `idf.py set-target esp32s3 && idf.py build`

> CI 中的 `esp32-build` 任务会按上述步骤尝试构建；由于上游 `main` 变动频繁，该任务当前为
> 信息性（`continue-on-error: true`），稳定后转为门禁。

## 4. 升级上游时的回归清单

- [ ] `idf.py build` 通过，且 `tools/check_warnings.py` 统计的板型警告为 0
- [ ] `self.motion.*`、`self.SkyEye.*`、`self.LocalOTA.*`、`self.system.*` 工具全部出现在 MCP 工具列表
- [ ] 管理后台可登录，`/api/status` 返回 `camera`、`action_owner`、`hardware_detected` 字段
- [ ] 天眼推流可停止（客户端占用检查生效）
- [ ] 本地 OTA 上传校验（魔数/工程名/版本/大小/SHA256）按预期拒绝非法固件
- [ ] 主机测试与静态检查通过：`firmware_skeleton/tests/run_host_tests.ps1`
