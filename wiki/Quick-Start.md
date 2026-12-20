# 快速上手

本页帮助你用最少步骤跑通「读代码、接主工程、编译、访问后台」的流程。

## 1. 准备环境

| 项目 | 要求 |
|---|---|
| 操作系统 | Windows / Linux / macOS |
| ESP-IDF | v6.1.1（已验证；v6.0.1+ 理论兼容，注意 IDF v6 不支持 Git Bash，Windows 用官方 `idf_shell.ps1`） |
| Python | ESP-IDF 环境要求版本 |
| 小智框架 | `78/xiaozhi-esp32` 主工程 |
| 目标芯片 | ESP32-S3 |
| 硬件 | 已完成焊接与基本供电的 550W 复刻板 |

> 上游 API 更新较快。如果编译时出现头文件或函数签名不匹配，优先对照你本地的小智主工程版本。

## 2. 获取代码或固件

**只想烧录、不改代码**：直接下载 [v3.1-moss 发布包](https://github.com/hongligongsi/MOSS-550W/releases/tag/v3.1-moss)，用固件包里的 `FLASH.txt` 命令烧录即可，跳过第 3～5 步。

**想自己编译**：

```bash
git clone https://github.com/78/xiaozhi-esp32.git
git clone https://github.com/hongligongsi/MOSS-550W.git
```

建议把两个仓库放在同级目录，方便拷贝板型。

## 3. 拷贝板型

```bash
cp -r MOSS-550W/firmware_skeleton/main/boards/esp-550w \
      xiaozhi-esp32/main/boards/
```

拷贝后应存在：

```text
xiaozhi-esp32/main/boards/esp-550w/
├── config.h
├── config.json
├── esp_550w_board.cc
├── stepper_motor.cc
├── ws2812_led.cc
├── admin_server.cc
└── mcp_tools/
```

## 4. 修改主工程

至少需要修改三处：

1. `main/Kconfig.projbuild`：增加 `BOARD_TYPE_ESP_550W`；
2. `main/CMakeLists.txt`：增加 `esp-550w` 分支；
3. 显式加入 `mcp_tools/*.cc`，因为上游默认只收集板型目录单层 `.cc`。

完整片段见 [构建与烧录](Build-and-Flash)。

## 5. 编译

```bash
cd xiaozhi-esp32
python scripts/build.py esp-550w
```

如果使用手动方式：

```bash
idf.py set-target esp32s3
idf.py menuconfig
idf.py build
```

在菜单中确认：

```text
Xiaozhi Assistant -> Board Type -> Esp 550W (MOSS 流浪地球)
```

## 6. 烧录

```bash
idf.py -p COM5 flash monitor
```

将 `COM5` 替换为实际串口。首次烧录建议使用 [发布页](https://github.com/hongligongsi/MOSS-550W/releases/tag/v3.1-moss) 的完整固件包（含 bootloader、分区表与 `generated_assets.bin`），或本地 `idf.py flash` 一次性烧全部 5 个产物。只烧 `xiaozhi.bin` 而沿用旧分区表会启动失败。详见 [烧录与验证](Flash-and-Verify-MOSS)。

## 7. 配网与访问后台

设备启动后按小智流程完成 WiFi 配网：手机连接设备热点 **`MOSS-550W-XXXX`**（无密码，`XXXX` 为 MAC 后两位，如 `7141`），浏览器打开 `http://192.168.4.1` 选择家庭 WiFi 并输入密码。

配网页已完成 **MOSS 550W 品牌化定制**（M 字标 + 深空黑/天眼红/荧光青科幻 HUD 风，与后台、OTA 页统一），支持中英文等十余种语言切换、WiFi 扫描与密码输入，完全保留小智上游的配网逻辑。配网成功后会显示品牌化的完成页。如遇组件更新导致页面还原，运行 `python firmware_skeleton/apply_provisioning_ui.py` 恢复，再执行 `python firmware_skeleton/main/boards/esp-550w/tools/mossify_provisioning.py` 重新换肤。

连接同一网络后访问（**用设备 IP**，IP 打印在串口日志中）：

```text
http://<设备IP>:8080
```

> IDF v6 下 mDNS 不可用，`moss-admin.local` 无法解析，请一律使用设备 IP。

天眼启动后，视频流单独使用 80 端口：

```text
http://<设备IP>/stream
```

后台首次打开需要输入管理员口令，默认 `moss-550w`；登录后请立即修改口令并保持仅局域网访问。详见 [Web 管理后台](Web-Admin)。

## 8. 第一次功能检查

建议按以下顺序测试：

1. OLED 是否正常点亮；
2. Web 后台是否能访问；
3. 电量读数是否合理；
4. 单颗 WS2812 是否能切换颜色；
5. 电机小角度、低转速转动；
6. 摄像头是否能初始化；
7. 天眼开关是否联动红灯、开启后是否自动弹出观看页；
8. 浏览器是否能打开 `/stream` 实时画面；
9. 后台 HUD 仪表（电量环 / Wi-Fi 雷达 / 云台罗盘 / 运行·内存环）是否读到真实数值；
10. MCP 工具是否出现在智能体工具列表中。

> 后台状态字段在本地静态预览时全为 `—` 属正常现象：静态页没有 `/api/status` 后端。需由设备托管或用「设备地址」栏连到真机。

## 常见失败点

- `idf.py` 找不到：没有加载 ESP-IDF 环境；
- 板型菜单中没有 550W：Kconfig 分支未添加；
- MCP 工具缺失：`mcp_tools/*.cc` 未加入 CMake；
- 后台打不开：设备未联网、IP 获取失败或 `:8080` 被拦截；
- 电机不转：检查 74HC595 接线、外部供电和相序；
- 电量为零：检查分压、ADC1 通道与校准系数。

更多问题见 [FAQ](FAQ)。
