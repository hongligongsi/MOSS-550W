# 上游框架补丁

本目录存放「必须改动小智上游框架源码」才能启用的功能补丁。板型目录 `main/boards/esp-550w/` 本身是即插即用的，但这些功能需要动 `main/audio/` 等上游核心文件，无法只靠拷贝板型目录完成。

## 补丁清单

| 补丁文件 | 功能 | 改动的上游文件 | 依赖 |
|---|---|---|---|
| `wakeword-runtime.patch` | 运行时修改唤醒词 | `main/audio/{audio_engine.h,audio_service.h,audio_service.cc,engines/afe_audio_engine.*,wake_words/custom_wake_word.*}` 共 7 个文件 | ESP32-S3 + PSRAM + MultiNet(mn7) 模型 |
| `wake-angle.patch` | 唤醒时云台转到唤醒姿态 | `main/boards/common/board.h`、`main/application.cc` 共 2 个文件（新增 `Board::OnWakeWordDetected` 虚回调，默认空实现） | 与板型 `Esp550wBoard::OnWakeWordDetected` 配合 |
| `time-sync.patch` | 统一 UTC + POSIX TZ 时区模型（SNTP 校时） | `main/ota.cc` 1 个文件（`server_time` 不再手工叠加 `timezone_offset`，由 `TimeSync` 设置的 TZ 负责本地显示） | 与板型 `time_sync.cc` 配合；不应用则该补丁仅在联网小智云端时出现双重时区偏移 |
| `wifi-ap-ssid.patch` | 自定义配网热点名称 | `main/boards/common/wifi_board.{h,cc}` 共 2 个文件（新增 `GetSsidPrefix()` 虚函数，默认仍为 `Xiaozhi`） | 与板型 `Esp550wBoard::GetSsidPrefix()` 配合（返回 `MOSS-550W`，热点显示 `MOSS-550W-XXXX`） |

## 镜像工程名钩子（release_build.ps1 自动写入）

本地 OTA 校验要求镜像 `esp_app_desc.project_name == "MOSS-550W"`（`mcp_tools/mcp_local_ota.cc`），
但编译工程是 `project(xiaozhi)`，且 IDF 在 `project()` 宏内部就把 PROJECT_NAME 定稿——
根 `CMakeLists.txt` 在 `project()` 之后再 set 已来不及，产物名也会跟着改、波及脚本与文档。

解决方案：`release_build.ps1` 在编译前确保编译树存在 `main/project_include.cmake`，内容一行：

```cmake
idf_build_set_property(PROJECT_NAME "MOSS-550W")
```

组件级 `project_include.cmake` 在各组件读取 PROJECT_NAME 构建属性之前执行
（`tools/cmake/build.cmake` 的 `__build_process_project_includes()` 先于 `add_subdirectory(${IDF_PATH})`），
esp_app_format 组件随后把该属性写入镜像描述符。该文件属于编译树（不入库），脚本每次构建幂等写入；
换机器或 `fullclean` 后首次构建会自动重建。

镜像版本号走另一条路：脚本把 `CONFIG_APP_PROJECT_VER_FROM_CONFIG=y` 与
`CONFIG_APP_PROJECT_VER="<FwVersion>"` 写入 `sdkconfig`（esp_app_format 的 Kconfig 官方覆写入口），
使每次发布的镜像版本随 `-FwVersion` 递增，满足 OTA「必须比当前新」的校验。

编译成功后脚本还会读取 `xiaozhi.bin` 的应用描述符，确认工程名与版本确实生效；随后把已验证镜像放入本机忽略跟踪的 `ota_host/`，并刷新跟踪中的 `update.json`（文件名、版本、SHA256、MD5 与大小）。因此从托管页推送时会选到刚构建且符合设备校验的新镜像。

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

**视觉皮肤：MOSS 550W 科幻 HUD**（深空黑底 `#04070d` + 天眼红 `#ff3b3b` + 荧光青 `#00e5ff`），
与设备端后台 `admin_page.html`、OTA 上传页同一视觉语言。若需从上游原版重新换肤，先执行：

```bash
python firmware_skeleton/main/boards/esp-550w/tools/mossify_provisioning.py
python firmware_skeleton/apply_provisioning_ui.py
```

换肤脚本只替换设计令牌、Logo（MOSS 之眼红色径向渐变 + 旋转扫描弧）与背景氛围层；
上游 i18n/表单/扫描/语言切换的 class 与脚本一概不动。

## 三界面视觉统一参考

| 界面 | 源文件 | 承载方式 |
|---|---|---|
| 设备管理后台（`:8080`） | `main/boards/esp-550w/admin_page.html` | `gen_admin_page.py` 转成 `admin_page.h/.cc` 编进固件 |
| 本地 OTA 上传页（moss-ota.local） | `main/boards/esp-550w/mcp_tools/mcp_local_ota.cc` 的 `kOtaHtml` | raw string 直接内嵌在 C++ 中 |
| 首次配网门户（192.168.4.1） | `main/boards/esp-550w/provisioning/*.html` | 上述恢复脚本写回组件 + 更新 CHECKSUMS |

三者共用一套 MOSS HUD 令牌：深空黑卡面、青色四角括号、红色标题/危险操作、
荧光青交互与数据、等宽字体、细网格 + 双径向光晕背景。

## 为什么不放进板型目录

`UpdateWakeWord()` 的调用链需要贯穿 `AudioService → AudioEngine → AfeAudioEngine → CustomWakeWord`，这些类都在上游 `main/audio/`，板型代码只能通过 `Application::GetInstance().GetAudioService()` 访问到最上层。因此无法仅在板型目录内实现。

## 上游版本

补丁基于本地编译工程的小智框架（`esp-idf v6.1.1` 兼容版本，`AfeAudioEngine` 含 `WakeDetector` 枚举的版本）。上游升级后请重新验证。
