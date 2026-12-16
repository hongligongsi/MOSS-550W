# 把 esp-550w 板型接入 xiaozhi-esp32 主工程（必读）

本骨架不是独立工程，而是一套**板型目录**。要编译，需放进小智主工程。以下是全部改动点。

---

## 0. 前置条件（版本很关键）

| 项 | 要求 | 说明 |
|----|------|------|
| 小智固件 | `78/xiaozhi-esp32` main 分支 | 上游已升级 **ESP-IDF v6.0.1+**，IDF 5.x 不再支持 |
| ESP-IDF | v6.0.1 或更高 | `idf.py --version` 确认 |
| 芯片 | ESP32-S3（N16R8：16MB Flash + 8MB PSRAM） | target=esp32s3 |
| 组件 | esp32-camera | 若未包含，见下方 `idf_component.yml` |

> 上游目录/API 变动较快。若你的 checkout 与本骨架签名不符（尤其 `mcp_server.h`、
> `camera.h`、Board 基类），以你本地头文件为准微调——本骨架已按 main 分支当前签名编写。

> ✅ **已在 ESP-IDF v6.1.1 + 上游 main 分支（2026-12）实测编译通过**。
> 板型源码已按下面的「IDF v6 适配记录」修正，直接拷贝即可编译。

---

## 0.5 IDF v6.1.1 适配记录（重要）

本骨架代码已针对 ESP-IDF **v6.1.1** 修正。若你从旧版资料或旧 checkout 拷贝，
请核对以下十处差异（本仓库的 `firmware_skeleton/` 全部已修好）：

| # | 位置 | 旧写法 | IDF v6 正确写法 |
|---|------|--------|-----------------|
| 1 | `main/CMakeLists.txt` 板型分支 | `font_puhui_basic_14_1` / `font_awesome_14_1` | `font_noto_sans_basic_14_1` / `font_material_symbols_14_1`（上游新增正则硬校验，仅认 `font_noto_sans_basic_X_Y`） |
| 2 | 三个 Web/OTA/天眼文件 | `#include <mdns.h>` + `mdns_init()` 等 | v6 **移除独立 mdns 组件**；已改为 `#if defined(CONFIG_ESP_550W_HAS_LEGACY_MDNS)` 条件编译，默认用设备 IP 访问 |
| 3 | `main/CMakeLists.txt` 依赖 | PRIV_REQUIRES 加 `mdns`、`json` | 删掉这两个（都不存在）；保留 `esp_http_server esp_timer esp_partition nvs_flash esp_http_client`。cJSON 由组件管理器自动解析，**不要**手动列 `json` |
| 4 | 三个 Web 文件 | `HTTPD_GET` / `HTTPD_POST` | `HTTP_GET` / `HTTP_POST` |
| 5 | OTA / 天眼 | `HTTPD_409_CONFLICT` / `HTTPD_503_SERVICE_UNAVAILABLE` / `HTTPD_409` / `HTTPD_503` | v6 枚举和字符串宏都删了；改用 `httpd_resp_set_status(req, "409 Conflict")` + `httpd_resp_send(..., HTTPD_RESP_USE_STRLEN)` |
| 6 | `mcp_local_ota.cc` | `esp_ota_handle_t h = nullptr`；`esp_ota_get_state_partition()` 单参 | handle 是 `uint32_t`，用 `0`；目标分区用 `esp_ota_get_next_update_partition(nullptr)`；`label` 是数组，判空用 `label[0]` |
| 7 | `camera_ov2640.cc` | `mbedtls_base64_encode(..., 0)` 六参 | 新版 mbedtls 只接受 5 参，删掉末尾 flags |
| 8 | `camera_ov2640.cc` / `mcp_syskey.cc` | `if (... && !evt->chunked)` | `esp_http_client_event_t` 无 `chunked` 成员，删掉该判断 |
| 9 | `mcp_syskey.cc` | `esp_efuse_mac_get_default()` + `<esp_efuse_mac.h>`；`esp_efuse_read_block(3,...)` | 用 `esp_read_mac(mac, ESP_MAC_WIFI_STA)` + `<esp_mac.h>`；块号写 `static_cast<esp_efuse_block_t>(3)` |
| 10 | `camera_ov2640.cc` | `extern "C" bool IsSkyEyeRunning()` | C++ 定义不能用 C 链接，去掉 `"C"`（否则链接报 undefined reference） |
| 11 | `mcp_syskey.cc` | `#include "config.h"`（子目录内） | 改 `#include "../config.h"`；`stepper_motor.h` 内也要 `#include "config.h"` |

**编译命令**（Windows + Git Bash 下需清除 `MSYSTEM` 等变量，否则 `install.bat`/`idf_tools.py` 拒绝执行）：

```bash
python scripts/build.py esp-550w        # 自动 set-target + 生成 sdkconfig + 编译
# 若 ninja 并发僵死：python <IDF_PATH>/tools/idf.py -j 1 build
```

实测结果：`Successfully created ESP32-S3 image`，产物 `build/xiaozhi.bin`（约 2.6 MB）。
烧录：`idf.py -p COM端口 flash monitor`（完整参数见编译末尾打印的 esptool 命令）。

---

## 1. 拷贝板型目录

```bash
# 假设已经 git clone 了 xiaozhi-esp32 并进入其根目录
cp -r firmware_skeleton/main/boards/esp-550w  <xiaozhi-esp32>/main/boards/
```

结果应得到 `<xiaozhi-esp32>/main/boards/esp-550w/`，内含 `config.h`、`config.json`、
`esp_550w_board.h/.cc`、`stepper_motor.*`、`power_manager.*`、`camera_ov2640.*`、
`ws2812_led.*`（双灯链灯效状态机）、`skyeye_stream.*`（天眼 MJPEG 推流）、
`admin_server.*`、`admin_page.*`、`mcp_tools/`（5 组工具文件）。

---

## 2. 改 `main/Kconfig.projbuild`

在 `choice BOARD_TYPE` 块内增加一项（注意 `depends on IDF_TARGET_ESP32S3`）：

```kconfig
config BOARD_TYPE_ESP_550W
    bool "Esp 550W (MOSS 流浪地球)"
    depends on IDF_TARGET_ESP32S3
```

---

## 3. 改 `main/CMakeLists.txt`

在板型 `if/elseif` 判断链里增加分支（OLED 128x64 选 14_1 字体）：

```cmake
elseif(CONFIG_BOARD_TYPE_ESP_550W)
    set(BOARD_DIR "esp-550w")
    set(BUILTIN_TEXT_FONT font_noto_sans_basic_14_1)
    set(BUILTIN_ICON_FONT font_material_symbols_14_1)
    set(DEFAULT_EMOJI_COLLECTION twemoji_32)
```

> 字体名必须是 `font_noto_sans_basic_<号>_<bpp>` 格式——上游 CMakeLists 有正则硬校验，
> 旧名 `font_puhui_basic_*` 会在 configure 阶段报 `Unsupported built-in text font name`。

**⚠️ 必须再补一段（否则 27 个专有 MCP 工具不会参与编译）：**

上游对板型目录用的是**单层** `file(GLOB boards/${BOARD_DIR}/*.cc)`，不递归子目录。
本骨架的 `mcp_tools/*.cc` 在子目录里，需在上段之后显式追加：

```cmake
if(CONFIG_BOARD_TYPE_ESP_550W)
    file(GLOB MCP_TOOL_SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/boards/esp-550w/mcp_tools/*.cc)
    list(APPEND SOURCES ${MCP_TOOL_SOURCES})
endif()
```

`ws2812_led.cc`、`skyeye_stream.cc`、`admin_server.cc`、`admin_page.cc`、`admin_auth.cc`、`camera_config.cc`、`action_guard.cc`、`board_info.cc`、`mcp_log.cc` 等都在板型根目录，会被单层 GLOB 自动收集，无需额外配置。
天眼推流默认使用 80 端口；若小智配网 portal 已占用该端口，天眼启动会返回错误，Web 与 MCP 均不会上报为运行中。
（`admin_page.cc` 由 `python tools/gen_admin_page.py` 从 `admin_page.html` 生成，改界面后记得重跑。）

---

## 4.（如缺组件）改 `main/idf_component.yml`

若工程中尚无 esp32-camera，追加：

```yaml
esp32-camera:
  git: https://github.com/espressif/esp32-camera.git
```

WS2812 灯链依赖 `led_strip` 驱动（上游 `SingleLed` 已用，通常工程自带）。
若编译报找不到 `led_strip.h`，再追加：

```yaml
espressif/led_strip: "^2.5.1"
```

后台管理界面用到 `esp_http_server` 等组件。在 `main/CMakeLists.txt` 的
`idf_component_register()` **之前**追加（不要放进 `if(CONFIG_BOARD_TYPE_ESP_550W)`，
CMake 早期展开阶段该符号未加载，会导致 append 不生效）：

```cmake
list(APPEND MAIN_PRIV_REQUIRES_EXTRA
    esp_http_server esp_timer esp_partition nvs_flash esp_http_client)
```

注意：**不要**加 `mdns`（IDF v6 已移除该组件）或 `json`（组件名不存在，cJSON 由组件管理器自动解析）。
若你的环境是 IDF v5 且仍有旧 mdns 组件，可定义 `CONFIG_ESP_550W_HAS_LEGACY_MDNS` 重新启用 mDNS。
原 `menuconfig` 里的 mDNS 开关说明（仅旧版适用）：在 `menuconfig` 里打开
`Component config → mDNS → Enable mDNS` 并把 `mdns` 加入 `PRIV_REQUIRES`。
`CONFIG_HTTPD_MAX_REQ_HDR_LEN` 建议 ≥ 1024（默认已是）。即使 mDNS 不可用，
后台仍可通过 `http://<设备IP>:8080` 访问，不影响使用。

---

## 5. 编译与烧录

```bash
# 方式 A：用官方 build.py（推荐，自动读 config.json）
python scripts/build.py esp-550w

# 方式 B：手动
idf.py set-target esp32s3
idf.py fullclean
idf.py menuconfig     # Xiaozhi Assistant -> Board Type -> Esp 550W
idf.py build flash monitor
```

首次烧录用完整固件包（bootloader + 分区表 + app）；后续可用官方 V2.1 的
`moss-ota.local` 本地 OTA 流程升级（但那会被作者原厂固件覆盖本骨架，
二者是不同 `type`，OTA 通道独立——见第 6 节警告）。

---

## 6. OTA 通道警告（重要）

`config.json` 里 `type = "esp-550w"` 是板型唯一标识。**不要把它改成其它板型的 type**，
否则：

- OTA 升级时自定义固件会被对应板型的官方标准固件覆盖；
- 设备可能变砖（GPIO 映射不匹配）。

本骨架是学习用途的独立板型，与作者原厂的激活/OTA 体系并行，互不覆盖。

---

## 7. 骨架边界（再次明确）

| 已实现 | 未实现 / 依赖云端 |
|--------|------------------------|
| Board 基类全部纯虚接口 | MOSS 人设提示词（云端下发） |
| I2C/OLED/摄像头/音频/电量初始化 | 激活 HMAC 服务端校验（仅客户端提交，不提供绕过） |
| 74HC595 步进电机驱动（异步 + 预设，可运行） | MOSS 人设相关云端交互 |
| 双灯链 WS2812 灯效状态机（可运行） | — |
| 天眼 MJPEG 推流、快照、状态接口（可运行） | — |
| 视觉解释云端 POST（`Explain()` 已实现） | — |
| 本地 OTA 网页托管、校验、进度、回滚 | — |
| 带鉴权的 Web 后台（口令/会话/CSRF/局域网限制/日志/配置导入导出） | — |
| 31 个 MCP 工具（27 专有 + 4 框架内置） | — |
| NVS 角度记忆、姿态预设、摄像头参数持久化 | — |

工具回调均已补全，不再有「骨架占位」；ESP-IDF 完整构建与真机外设验证仍需在实际硬件上完成。
