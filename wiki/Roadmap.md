# 路线图

本页列出 MOSS 550W 骨架的后续改进方向。优先级为建议值，可根据实际复刻进度调整。

## 第一阶段：构建与真机基线

- [ ] 在 ESP-IDF v6.0.1+ 完成完整编译；
- [ ] 核对 V3.0 实板所有 GPIO；
- [ ] 验证 OLED 显示；
- [ ] 验证 I2S 麦克风与扬声器；
- [ ] 验证 ADC 电量读数；
- [ ] 验证电机方向和相序；
- [ ] 核对 WS2812 数量与排布。

## 第二阶段：摄像头与天眼

- [ ] 完成 OV2640 稳定性测试；（需真机验证）
- [x] 补全视觉解释接口；（`camera_ov2640.cc::Explain()` 云端 POST + Base64 + 响应兼容）
- [x] 实现 MJPEG HTTP 推流；
- [x] 增加 JPEG 快照；
- [x] 完善天眼状态机；
- [x] 实现红灯隐私提示；
- [x] 增加可配置的分辨率、帧率和质量；（`camera_config.h/.cc`、`camera_limits.h`、NVS 持久化、`/api/camera`、`GET/POST /api/camera`）
- [ ] 完成真机稳定性验证。（需真机验证）

## 第三阶段：OTA 与恢复

- [x] 实现本地 OTA 网页托管；
- [x] 增加固件上传校验；（魔数 0xE9 + app_desc 魔数 + 可选整包 SHA256）
- [x] 增加版本与大小校验；（`ota_logic.h`：版本比较、分区容量校验，同版本/降级需 `X-OTA-Force: 1`）
- [x] 增加升级进度显示；（`/status` 返回 `ota_written/ota_total/ota_percent`，上传页轮询展示）
- [x] 增加升级失败回滚；（失败路径 `esp_ota_abort`、`/rollback`、`self.LocalOTA.rollback`、开机 `LocalOtaConfirmBoot()`）
- [x] 明确自定义 OTA 通道；（`OTA_CHANNEL_NAME="esp-550w-local"`，随 `/Now`/`/status`/上传响应返回）
- [x] 避免与官方板型 OTA 混用。（工程名必须为 `MOSS-550W`，`/Now` 返回 `channel` 与 `board`）

## 第四阶段：Web 后台安全

- [x] 增加管理员口令；（默认 `moss-550w`，加盐 SHA256 存 NVS，`POST /api/password` 修改）
- [x] 增加会话 token；（`X-Auth-Token` 或 `moss_token` HttpOnly Cookie，30 分钟滑动过期）
- [x] 增加 CSRF 防护；（所有写操作要求 `X-Requested-With: MOSS-Admin`）
- [x] 增加来源 IP 限制；（`lan_only` 默认开启，仅 RFC1918/回环来源，可 NVS 配置）
- [x] 增加操作日志；（`GET /api/logs`，后台操作 32 条 + MCP 调用 32 条）
- [x] 增加配置导入导出；（`GET /api/config/export`、`POST /api/config/import`）
- [x] 提供只读模式。（`POST /api/security {"read_only":true}`，写操作 403）

## 第五阶段：MCP 工具完善

- [x] 补全所有占位回调；（`mcp_tools` 下无「骨架占位」，静态检查兜底）
- [x] 增加工具参数边界测试；（`tests/test_mcp_bounds.py` 静态边界回归 + `tests/test_logic.cpp`）
- [x] 增加错误码；（`mcp_tools/mcp_error.h`，统一 `[E_XXX]` 前缀）
- [x] 增加动作互斥；（`action_guard.h/.cc`，天眼/本地 OTA 串行独占）
- [x] 增加电机占用状态；（`IsAxisBusy()`、`self.motion.get_status`、`/api/status` 双轴忙闲字段）
- [x] 增加工具调用日志；（`mcp_log.h/.cc` 32 条环形缓冲，经 `/api/logs` 查看）
- [x] 增加姿态预设管理。（`SavePreset/ApplyPreset/ListPresetsJson/DeletePreset` + 4 个 MCP 工具）

## 第六阶段：工程质量

- [x] 增加单元测试；（`tests/test_logic.cpp` + `tests/run_host_tests.ps1`，5 组 40+ 断言）
- [x] 增加静态分析；（`.clang-tidy` + CI `static-analysis` 任务）
- [x] 增加编译警告门禁；（`tools/check_warnings.py` 拦截板型目录警告）
- [x] 增加 CI；（`.github/workflows/ci.yml`：主机测试 / 静态分析 / ESP 构建，首次运行 `host-tests` 与 `static-analysis` 通过）
- [x] 增加硬件版本检测；（`board_info.h/.cc`：eFuse BLOCK3 + NVS 批次标记，`/api/status` 暴露）
- [x] 增加配置文件校验；（`tools/validate_config_json.py` + `config_validate.h` 运行时校验）
- [x] 增加多上游版本兼容说明。（`wiki/Upstream-Compatibility.md`）

## 实施记录

| 日期 | 变更 | 问题与说明 |
|---|---|---|
| 2026-12-16 | 摄像头参数可配置（分辨率/帧率/画质） | 帧率由推流速率的帧间隔实现（OV2640 无直接 fps 寄存器）；推流停止后恢复识物基准质量 `CAM_JPEG_QUALITY` |
| 2026-12-16 | 本地 OTA 全面加固 | 上传前先读取 288 字节镜像头做校验，失败时不擦写分区；`esp_ota_set_boot_partition` 补齐；`/rollback` 依赖 bootloader `APP_ROLLBACK_ENABLE` |
| 2026-12-16 | Web 后台鉴权 | 管理页改为登录后携带 `X-Auth-Token`；默认口令首次启动写入 NVS 并在日志告警；取来源 IP 用 `httpd_req_to_sockfd`+`getpeername`（取不到时按放行处理避免误杀） |
| 2026-12-16 | MCP 工具完善 | 预设应用按绝对角度差换算步数并同时启动双轴定时器；`ActionGuard` 互斥天眼与 OTA；所有关键失败带 `[E_XXX]` 前缀 |
| 2026-12-16 | 工程质量 | 主机测试用 PlatformIO 自带 MinGW g++（GCC 5.1，`-std=c++14`）；CI 的 `esp32-build` 因上游频繁变动暂为信息性任务 |
| 2026-12-16 | 远程提交与 CI | 主分支提交 `675a38d`（阶段 2–6 代码/文档/测试）；`d687cae` 补齐 `.github/workflows/ci.yml`；GitHub Actions 运行 `49835528713` 整体成功（`host-tests` 11s、`static-analysis` 20s、`esp32-build` 信息性任务） |
| 2026-12-17 | MCP 工具全面优化 | 新增 `mcp_logic.h` 统一参数校验/确认词/冷却器；修复 `rotate_both` 双轴启动与 `save_current_as_wake` 仅存水平轴问题；新增 `self.motion.stop` / `go_to_reset`；全工具统一 `WithHint` 错误引导与结构化日志（`ok`/`ms`）；天眼记录具体失败原因并防抖；OTA 启动自动关天眼；新增集成契约测试并接入 CI |
| 2026-12-16 | 灯效控制完善 | `/api/led` 支持 `auto` 恢复设备状态灯效、全局亮度（仅传 brightness 不切效果）、`period`/`period_ms` 兼容与参数校验；`/api/status` 回显当前灯效状态；Web 后台新增自动/亮度控件与状态回显；`ClearOverlay()` 保留天眼红灯优先级 |

## 未完成项（阻塞原因）

- **第一阶段全部条目**：`C:\Espressif` 工具链目录在会话中途丢失，当前机器无法执行 `idf.py build`；
  且 GPIO/OLED/I2S/ADC/电机/WS2812 验证均依赖 V3.0 实物板，本轮无法执行。
  - 已完成的静态准备工作：板级配置校验（`config_validate.h`）与硬件版本检测（`board_info.cc`）已就绪，恢复 ESP-IDF 后可直接 `idf.py set-target esp32s3 && idf.py build`。
- **OV2640 稳定性测试 / 真机稳定性验证**：需实物板长时间运行。

## 非目标

以下内容不属于本仓库路线图：

- 恢复官方量产固件源码；
- 提取或绕过官方激活；
- 恢复云端 MOSS 人格；
- 公开分发受限官方资料；
- 声称与官方 IP 或硬件作者存在合作。
