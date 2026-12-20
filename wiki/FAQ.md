# 常见问题

## 通用

### 这是官方固件源码吗？

不是。这是基于小智开源框架和公开硬件资料重新编写的板型学习骨架，不包含官方量产固件源码。

### 和原厂固件有什么区别？

主要有三点：

- **无需激活码**：原厂固件需要作者私有管理的激活码与授权服务；本复刻实现不接入原厂激活校验，接入小智云端即可使用，但不提供、不提取、不伪造任何授权信息。
- **开发自由度更高**：原厂是闭源二进制；本项目 MIT 开源、带详细中文注释、可编译可烧录，板型与外设代码可自由二次开发。
- **功能更多**：新增设备端 Web 管理后台、天眼 MJPEG 推流、系统与版本监控、电脑直连真机调试等原厂未公开的能力。

相同的部分（GPIO 映射、步进电机、红灯逻辑、MCP 工具规模）依据公开资料对齐。

### 为什么没有 MOSS 人格？

MOSS 人格配置在小智云端智能体中，不在 ESP32 固件里。本地骨架只负责硬件和工具接口。

### 可以直接烧录到官方板吗？

需要先确认硬件版本、模组、引脚和电源设计。当前骨架按 ESP32-S3 N16R8 和公开引脚映射编写，真机烧录前应逐项核对。

### 有编译好的固件可以直接烧吗？

有。[v3.1-moss 发布页](https://github.com/hongligongsi/MOSS-550W/releases/tag/v3.1-moss)提供可烧录固件包（5 个 bin + `manifest.json` + `FLASH.txt`，另附网页烧录器）和源码包。两种方式都不用自己搭建 IDF 环境：① 下载固件包解压后按 `FLASH.txt` 里的命令用 esptool 烧；② 更省事的是解压后双击包内 `web_flasher/start_flasher.bat`，在 Chrome / Edge 里浏览器直烧（需本机 Python 3，固件已随包缓存，离线可用）。详见 [烧录与验证](Flash-and-Verify-MOSS)。

## 编译

### 为什么 IDF 5.x 编译失败？

上游小智框架已升级到 ESP-IDF v6.0.1+，请使用兼容版本。

### 为什么 27 个专有 MCP 工具没有注册？

检查 `main/CMakeLists.txt` 是否对板型目录和工具子目录都做了源文件收集：

```cmake
if(CONFIG_BOARD_TYPE_ESP_550W)
    file(GLOB BOARD_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/boards/esp-550w/*.cc)
    file(GLOB MCP_TOOL_SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/boards/esp-550w/mcp_tools/*.cc)
    list(APPEND SOURCES ${BOARD_SOURCES} ${MCP_TOOL_SOURCES})
endif()
```

上游对板型目录的单层 `file(GLOB)` 不会递归 `mcp_tools/`，必须显式追加。

### 为什么找不到 `led_strip.h`？

在 `idf_component.yml` 中加入兼容版本的 LED Strip 组件，并重新运行组件管理器。

### 为什么后台编译失败？

确认 `PRIV_REQUIRES` 包含：

- `esp_http_server`
- `mdns`
- `json`

并在 `menuconfig` 中启用 mDNS。

### Windows 下 `idf.py` 报不支持 Git Bash 怎么办？

ESP-IDF v6 不支持 MSYS/Git Bash。请打开桌面 `ESP-IDF v6.1.1.lnk`（它加载 `D:\Espressif\idf_shell.ps1`），在 PowerShell 中执行 `idf.py`；或在 PowerShell 中先 `. 'D:\Espressif\idf_shell.ps1'` 再操作。

### 编译报 `nvs_erase_namespace` 未声明？

IDF v6 没有这个 API。恢复出厂设置改用 `nvs_erase_all`（打开 namespace 后清空当前 namespace 全部键值），见 `admin_server.cc` 的 `POST /api/factory/reset`。

## 电机

### 电机不转

依次检查：

1. 外部供电；
2. 共地；
3. 74HC595 三根信号线；
4. ULN2003 输出；
5. 电机相序；
6. 急停状态；
7. 是否正在执行其他动作。

### 电机方向相反

调整相序或方向参数。不要通过频繁反接电源测试。

### 电机抖动但不转

检查：

- 是否使用完整八拍；
- 转速是否过高；
- 供电是否不足；
- 74HC595 锁存时钟是否正常；
- ULN2003 是否过热。

### 断电后角度丢失

确认 NVS 初始化和保存逻辑成功，并检查是否调用了角度持久化接口。

## 灯效

### WS2812 不亮

检查数据线、供电、共地、GPIO 占用和 `led_strip` 初始化。

### 只有第一颗灯正常

检查灯珠数量配置和颜色顺序。

### `/stream` 返回 503

常见原因：

- 天眼尚未启动；
- 已有 2 个视频客户端；
- 摄像头不可用；
- 80 端口被配网服务占用。

访问 `http://<设备IP>/status` 查看推流状态，或关闭后台预览释放客户端名额。

### 天眼红灯不灭

检查天眼状态是否停止，以及 `SetRedBreathLevel(0)` 是否执行。

### 设备状态与红灯冲突

这是设计行为。启动、配网、升级和激活状态下，设备状态灯效优先于天眼红灯覆盖层。

## 摄像头

### 摄像头初始化失败

检查：

- SCCB 是否正常；
- 排线方向；
- XCLK、PCLK、VSYNC、HREF；
- 供电；
- 摄像头模块型号；
- `esp32-camera` 配置。

### 拍照工具不可用

确认框架内置 `self.camera.take_photo` 已注册，并且摄像头初始化成功。

## 电量

### 电量始终为 0

检查：

- 是否误接到 ADC2；
- 分压电阻是否正确；
- ADC 校准系数；
- 电池是否实际连接；
- 是否使用 GPIO8 / ADC1-CH7。

### 电量跳变

增加软件滤波，检查供电稳定性和 ADC 参考电压。

## Web 后台

### 天眼有状态但没有画面

检查 `/status` 是否为 `running:true`，串口是否出现 `capture failed`，以及 OV2640 排线、供电和 SCCB 是否正常。80 端口被占用时服务不会启动。

### `moss-admin.local` 打不开

这是预期行为：IDF v6 下 mDNS 组件不可用，该域名无法解析。请直接使用串口日志打印的设备 IP：

```text
http://<设备IP>:8080
```

### 后台默认口令是什么？

默认口令为 `moss-550w`（`ADMIN_DEFAULT_PASSWORD`），首次启动写入 NVS 并打印告警日志。登录后请立即通过 `POST /api/password` 或后台修改。后台已内置会话 token、CSRF 校验、`lan_only` 来源 IP 限制与只读模式，但仍建议仅用于可信局域网。

### 恢复出厂设置会清掉什么？

只清 MOSS 自建的 7 个配置命名空间：后台口令、唤醒词、相机参数、电机预设/基准、时区/NTP、MQTT、OLED 设置。**保留** Wi-Fi 配网凭据、云端绑定（`sys_activation`）、出厂硬件信息（`factory`）与运动控制密码（`sys_pwd`）。所以恢复后设备不会掉线、不用重新配网，只是 MOSS 配置与后台口令回到默认 `moss-550w`。需在后台输入 `FACTORY` 二次确认。

### 点「开启天眼」没弹大窗？

默认会弹，偏好可能被关掉了：检查天眼卡片里的「开启时自动弹大窗」开关是否打开。若浏览器拦截了弹窗，后台会 toast 提示改点「直播页」按钮——这是等价的兜底入口。卡片内的小预览始终显示，不依赖弹窗。

### 后台状态全是 `—`？

说明页面没有连到设备后端。若是用浏览器直接打开本地 `admin_page.html` 静态预览，需在顶部「设备地址」栏填入 `192.168.x.x:8080` 并点连接；由设备 `:8080` 托管时则自动同源取数。这不是页面故障。

## 激活

### 为什么没有激活码或万能激活码？

激活码由官方渠道管理。本项目不提供、不提取、不伪造授权信息。

### 激活失败怎么办？

确认：

- 激活码是否有效；
- 网络是否正常；
- 服务端是否可达；
- 设备是否已绑定；
- 时间与证书是否正常。
