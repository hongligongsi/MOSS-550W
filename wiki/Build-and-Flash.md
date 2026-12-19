# 构建与烧录

本页说明如何把 `esp-550w` 板型接入小智主工程并生成固件。

## 前置版本

| 项目 | 版本 |
|---|---|
| ESP-IDF | v6.1.1（推荐，已验证；注意 IDF v6 不支持 Git Bash，Windows 请用桌面 `ESP-IDF v6.1.1.lnk` / `D:\Espressif\idf_shell.ps1`） |
| 小智框架 | `78/xiaozhi-esp32` 当前主分支 |
| 目标 | `esp32s3` |
| Flash / PSRAM | 建议 16MB / 8MB（N16R8） |

检查 ESP-IDF：

```bash
idf.py --version
python --version
```

## 1. 拷贝板型目录

```bash
cp -r MOSS-550W/firmware_skeleton/main/boards/esp-550w \
      xiaozhi-esp32/main/boards/
```

## 2. 增加 Kconfig 板型

编辑 `main/Kconfig.projbuild`，在 `choice BOARD_TYPE` 中增加：

```kconfig
config BOARD_TYPE_ESP_550W
    bool "Esp 550W (MOSS 流浪地球)"
    depends on IDF_TARGET_ESP32S3
```

## 3. 增加 CMake 分支

编辑 `main/CMakeLists.txt`，在板型判断链中增加：

```cmake
elseif(CONFIG_BOARD_TYPE_ESP_550W)
    set(BOARD_DIR "esp-550w")
    set(BUILTIN_TEXT_FONT font_puhui_basic_14_1)
    set(BUILTIN_ICON_FONT font_awesome_14_1)
    set(DEFAULT_EMOJI_COLLECTION twemoji_32)
```

### 3.1 必须显式加入 MCP 工具源码

上游通常使用单层通配符收集板型源码：

```cmake
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/boards/${BOARD_DIR}/*.cc)
```

它不会自动收集 `mcp_tools/` 子目录，因此增加：

```cmake
if(CONFIG_BOARD_TYPE_ESP_550W)
    file(GLOB MCP_TOOL_SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/boards/esp-550w/mcp_tools/*.cc)
    list(APPEND SOURCES ${MCP_TOOL_SOURCES})
endif()
```

## 4. 组件依赖

摄像头：

```yaml
esp32-camera:
  git: https://github.com/espressif/esp32-camera.git
```

如果缺少 `led_strip.h`：

```yaml
espressif/led_strip: "^2.5.1"
```

天眼推流和 Web 后台都使用 ESP-IDF 自带的：

- `esp_http_server`
- `mdns`
- `json`

确认 `main/CMakeLists.txt` 的 `PRIV_REQUIRES` 包含对应组件。若 mDNS 未启用，在 `menuconfig` 中打开：

```text
Component config -> mDNS -> Enable mDNS
```

## 5. 编译

推荐方式：

```bash
python scripts/build.py esp-550w
```

手动方式：

```bash
idf.py set-target esp32s3
idf.py fullclean
idf.py menuconfig
idf.py build
```

编译日志中重点检查：

- 板型是否为 `esp-550w`；
- Flash 与 PSRAM 配置是否符合实际模组；
- 是否包含 `mcp_tools/*.cc`；
- 是否存在未解析符号；
- 是否存在 GPIO 或 I2S 外设冲突。

天眼服务默认监听 80 端口。如果小智配网 portal 已占用该端口，天眼启动会失败；请在已连接 WiFi 的正常工作状态下启动天眼。

## 6. 烧录

```bash
idf.py -p COM5 flash monitor
```

Linux 常见设备：

```bash
idf.py -p /dev/ttyUSB0 flash monitor
```

首次烧录必须包含：

- bootloader；
- 分区表；
- app；
- 必要的 OTA 初始数据。

### 一键打包发布

仓库根目录的 `release_build.ps1` 会依次：加载 IDF → 同步 `firmware_skeleton` 权威源码到编译工程 → 重新生成内嵌页 → `idf.py build` → 收集 5 个 bin → 计算 SHA256 → 生成 `manifest.json` / `FLASH.txt` → 打固件包与源码包。

```powershell
# PowerShell 中运行，复用已有构建产物可加 -SkipBuild
.\release_build.ps1
```

脚本必须保留 **UTF-8 BOM**（PS 5.1 按 GBK 解读无 BOM 的中文脚本会报语法错误）；生成 `manifest.json` 用无 BOM 写入，否则标准 JSON 解析失败。

## 7. OTA 注意事项

发布构建默认版本为 `3.1.0`，可用 `-FwVersion '3.1.1'` 指定新的点分数字版本。脚本会在编译前确保 `xiaozhi-esp32/main/project_include.cmake` 将镜像工程名设为 `MOSS-550W`，并把版本写入 `sdkconfig` 的 `CONFIG_APP_PROJECT_VER`。构建日志应出现 `App "MOSS-550W" version: <版本>`；若工程名仍显示 `xiaozhi`，不要用该镜像进行 OTA。

`config.json` 中的 `type` 是 OTA 板型标识：

```json
{
  "type": "esp-550w"
}
```

不要随意把它改成其他板型，否则 OTA 服务可能返回其他硬件的官方固件，导致 GPIO 不匹配甚至无法启动。

## 8. 修改 Web 页面

编辑源文件：

```text
main/boards/esp-550w/admin_page.html
```

重新生成内嵌页面：

```bash
python main/boards/esp-550w/tools/gen_admin_page.py
```

不要直接修改 `admin_page.h` 和 `admin_page.cc`，它们会在下次生成时被覆盖。

## 9. 常见编译错误

### 找不到 `esp_camera.h`

补充 `esp32-camera` 组件，并确认组件管理器已运行。

### 找不到 `led_strip.h`

确认 LED 驱动组件版本与 ESP-IDF 兼容。

### `mcp_server.h` 中函数签名不匹配

上游接口发生变化。对照本地头文件，调整：

- `McpServer::AddTool` 参数；
- `Camera` 虚函数；
- `Board` / `WifiBoard` 纯虚接口。

### `mcp_tools` 中的函数未定义

检查是否将子目录 `.cc` 追加到 `SOURCES`。

### mDNS 未定义

确认已启用 mDNS 组件并加入 `PRIV_REQUIRES`。
