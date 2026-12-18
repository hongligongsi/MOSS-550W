# 上游框架补丁

本目录存放「必须改动小智上游框架源码」才能启用的功能补丁。板型目录 `main/boards/esp-550w/` 本身是即插即用的，但这些功能需要动 `main/audio/` 等上游核心文件，无法只靠拷贝板型目录完成。

## 补丁清单

| 补丁文件 | 功能 | 改动的上游文件 | 依赖 |
|---|---|---|---|
| `wakeword-runtime.patch` | 运行时修改唤醒词 | `main/audio/{audio_engine.h,audio_service.h,audio_service.cc,engines/afe_audio_engine.*,wake_words/custom_wake_word.*}` 共 7 个文件 | ESP32-S3 + PSRAM + MultiNet(mn7) 模型 |
| `wake-angle.patch` | 唤醒时云台转到唤醒姿态 | `main/boards/common/board.h`、`main/application.cc` 共 2 个文件（新增 `Board::OnWakeWordDetected` 虚回调，默认空实现） | 与板型 `Esp550wBoard::OnWakeWordDetected` 配合 |
| `time-sync.patch` | 统一 UTC + POSIX TZ 时区模型（SNTP 校时） | `main/ota.cc` 1 个文件（`server_time` 不再手工叠加 `timezone_offset`，由 `TimeSync` 设置的 TZ 负责本地显示） | 与板型 `time_sync.cc` 配合；不应用则该补丁仅在联网小智云端时出现双重时区偏移 |
| `wifi-ap-ssid.patch` | 自定义配网热点名称 | `main/boards/common/wifi_board.{h,cc}` 共 2 个文件（新增 `GetSsidPrefix()` 虚函数，默认仍为 `Xiaozhi`） | 与板型 `Esp550wBoard::GetSsidPrefix()` 配合（返回 `MOSS-550W`，热点显示 `MOSS-550W-XXXX`） |

## 应用方法

在 `xiaozhi-esp32/` 工程根目录（补丁路径以 `main/` 为前缀）：

```bash
git apply /path/to/MOSS-550W/firmware_skeleton/patches/wakeword-runtime.patch
```

应用后按正常流程编译。若提示 `patch does not apply`，说明上游版本已变化，需按 `wiki/Wake-Word.md` 第 7 节的接口说明手工移植（改动很小，均为转发接口）。

## 配网页面定制（esp-wifi-connect managed component）

配网门户 `wifi_configuration.html` / `wifi_configuration_done.html` 属于从组件仓库拉取的
`managed_components/78__esp-wifi-connect/`，被 `.gitignore` 忽略，`fullclean` 或换机器会还原成上游原版。
本项目把 **MOSS 550W 品牌化后的两个页面**作为权威副本存在
`firmware_skeleton/main/boards/esp-550w/provisioning/`，并提供一键恢复脚本：

```bash
# 在仓库根目录执行（需已 build 过一次、组件已拉取）
python firmware_skeleton/apply_provisioning_ui.py
```

脚本会把页面写回组件 `assets/`，并同步更新 `CHECKSUMS.json` 的 size/hash——
否则 IDF 组件管理器会在构建时校验失败、自动还原成上游页面。
定制内容：Apple System Colors 设计令牌、MOSS 550W M 字标 + 中英副标、SF/PingFang 字体栈，
保留上游 i18n/表单/扫描/语言切换全部逻辑，仅替换视觉皮肤。

## 为什么不放进板型目录

`UpdateWakeWord()` 的调用链需要贯穿 `AudioService → AudioEngine → AfeAudioEngine → CustomWakeWord`，这些类都在上游 `main/audio/`，板型代码只能通过 `Application::GetInstance().GetAudioService()` 访问到最上层。因此无法仅在板型目录内实现。

## 上游版本

补丁基于本地编译工程的小智框架（`esp-idf v6.1.1` 兼容版本，`AfeAudioEngine` 含 `WakeDetector` 枚举的版本）。上游升级后请重新验证。
