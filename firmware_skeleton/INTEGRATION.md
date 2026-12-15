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
    set(BUILTIN_TEXT_FONT font_puhui_basic_14_1)
    set(BUILTIN_ICON_FONT font_awesome_14_1)
    set(DEFAULT_EMOJI_COLLECTION twemoji_32)
```

**⚠️ 必须再补一段（否则 17 个 MCP 工具不会参与编译）：**

上游对板型目录用的是**单层** `file(GLOB boards/${BOARD_DIR}/*.cc)`，不递归子目录。
本骨架的 `mcp_tools/*.cc` 在子目录里，需在上段之后显式追加：

```cmake
if(CONFIG_BOARD_TYPE_ESP_550W)
    file(GLOB MCP_TOOL_SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/boards/esp-550w/mcp_tools/*.cc)
    list(APPEND SOURCES ${MCP_TOOL_SOURCES})
endif()
```

`ws2812_led.cc`、`skyeye_stream.cc`、`admin_server.cc`、`admin_page.cc` 都在板型根目录，会被单层 GLOB 自动收集，无需额外配置。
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

后台管理界面用到 `esp_http_server`、`mdns`、`cJSON`，都是 ESP-IDF 内置组件
（`main/CMakeLists.txt` 的 `PRIV_REQUIRES` 需含 `esp_http_server`、`mdns`、`json`，
上游通常已包含）。若 mDNS 相关函数报未定义，在 `menuconfig` 里打开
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

| 已实现 | 未实现（占位/依赖云端） |
|--------|------------------------|
| Board 基类全部纯虚接口 | MOSS 人设提示词（云端下发） |
| I2C/OLED/摄像头/音频/电量初始化 | 激活 HMAC 服务端校验（不提供绕过） |
| 74HC595 步进电机驱动（可运行） | 视觉解释云端 POST |
| **双灯链 WS2812 灯效状态机（可运行）** | 本地 OTA 网页托管（状态占位） |
| **天眼 MJPEG 推流、快照、状态接口（可运行）** | — |
| 21 个 MCP 工具注册框架 | MOSS 人设相关云端交互 |
| NVS 角度记忆 | — |

占位函数都标注了 `骨架占位`，可直接在此基础上补全。
