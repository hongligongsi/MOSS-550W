# 烧录与验证 MOSS 唤醒词

本页给出把带自定义唤醒词的固件烧录到 550W 板子、并验证 MOSS 唤醒词生效的完整步骤。

## 0. 固件产物位置

**推荐**：从 [v3.1-moss Release](https://github.com/hongligongsi/MOSS-550W/releases/tag/v3.1-moss) 下载固件包 `MOSS-550W-v3.1-moss-*.zip`（以 Release 页面实际附件为准），包内已含 5 个 bin、`manifest.json`（地址 + SHA256）、可直接复制的 `FLASH.txt`，以及带本地固件缓存的网页烧录器 `web_flasher/`。（旧版 v3.0-moss 仍保留在 Releases 页面。）

本地编译产物在工程 `xiaozhi-esp32/build/`：

| 文件 | v3.1-moss 大小 | 烧录地址 |
|---|---|---|
| `bootloader/bootloader.bin` | 由构建决定 | `0x0` |
| `partition_table/partition-table.bin` | 由构建决定 | `0x8000` |
| `ota_data_initial.bin` | 由构建决定 | `0xd000` |
| `xiaozhi.bin` | 4,493,360 B（0x449030） | `0x20000` |
| `generated_assets.bin` | 2,951,602 B | `0xc00000` |

> 上表 app 大小为 2026-12-20 v3.1-moss 构建（ESP-IDF v6.1.1、`partitions/v2/16m_550w.csv`、含 esp-dl 人形追踪；镜像头 `MOSS-550W` / `3.1.0`）。**以发布包 `FLASH.txt` 或本地 `build/flash_args` 为准**；只手工烧 `xiaozhi.bin` 到旧地址或沿用旧分区表会启动失败。首次烧录或改过分区表时先 `idf.py erase_flash`。

`generated_assets.bin` 内含 `srmodels.bin`（mn7_cn 语音模型，约 2.6MB）和 `index.json`（唤醒词配置：`mo si` → MOSS）。**这个文件必须一起烧录**，否则 MultiNet 引擎找不到模型，MOSS 唤醒词不会生效。

> 本项目用 assets 分区放模型，不用 esp-sr 的 model 分区，所以没有独立的 `srmodels.bin` 文件——它被打进了 `generated_assets.bin`。

## 0.1 网页烧录器（零安装，推荐新手）

不想装 ESP-IDF / Python esptool，可用项目自带的网页烧录器，在 Chrome / Edge 里直接把固件烧进板子。

**准备**

- Chrome / Edge 89+；页面必须运行在 `localhost` 或 HTTPS 下，**不要直接双击 `file://` 打开**；
- 用 Type-C **数据线**连接 550W 板子，打开电源开关，确认系统里出现串口。

**启动方式**

1. 从 [v3.1-moss Release](https://github.com/hongligongsi/MOSS-550W/releases/tag/v3.1-moss) 下载固件包并解压；
2. 进入解包目录的 `web_flasher/`，双击 `start_flasher.bat`（需要本机装有 Python 3）；它会启动 `http://localhost:8765/` 并自动打开浏览器。发布包内已自带 `web_flasher/firmware/`（同版本 5 个 bin，SHA256 与顶层固件一致），换台电脑解压即可离线载入固件；
3. 仓库内也可直接运行 `web_flasher/start_flasher.bat`（需先有 `releases/` 发布包供自动同步）；在线入口部署后为 `https://hongligongsi.github.io/MOSS-550W/web_flasher/`。

**页面五步**

1. 环境检查 → 2. 选择串口并识别芯片 → 3. 载入固件 → 4. SHA256 校验并写入 5 个分区 → 5. 硬复位，热点 `MOSS-550W-XXXX` 出现。

固件来源支持三级回退，点同一个「载入固件（本地优先）」按钮即可：

1. **本地 `firmware/` 目录（推荐，无需外网）**：`start_flasher.bat` 启动时会调用 `prepare_firmware.py`，自动把 `releases/` 里最新的固件包同步到 `web_flasher/firmware/`；页面直接读这里，不访问 GitHub；
2. **GitHub 在线拉取**：本地目录缺失时回退，自动下载最新 Release 的 zip 并解压；
3. **手动选择本地文件**：前两种都失败时，点「选择本地固件文件」——**直接选固件包 `.zip` 即可（页面内解包，免解压）**；旧版页面则需按住 Ctrl 多选解压后的 `manifest.json` + 5 个 bin。

三种方式都逐文件校验 SHA256，不匹配直接拒绝烧录。固件二进制不进 git（走 Release 分发），因此从仓库直接运行时，需先有 `releases/` 发布包才会自动同步本地固件；在线 Pages 入口不带固件缓存，GitHub 拉取失败（网络原因）时用方式 ③ 选 zip 最省事。

**参数**：固定 `ESP32-S3 / DIO / 80MHz / 16MB`。**首次烧录或换分区表勾选「全片擦除」**；普通重烧不勾，可保留 NVS 里的配网信息。

**注意**

- 优先用本地固件模式：不依赖 GitHub 和 CDN，国内网络也能用；只有本地目录缺失时才回退在线模式；
- **必须在独立 Chrome / Edge 窗口打开**，不要在工作台预览面板（iframe）里操作——iframe 会被浏览器禁止访问串口，也无法请求外网；
- 若一直停在「正在同步芯片」，按住 BOOT 再点按 RST 进入手动下载模式后重试；
- 现网 V2.1 设备必须先用网页烧录器（或 esptool）烧一次 v3.1-moss，才能使用后续 HTTP OTA——旧固件没有强制升级旁路。

## 1. 上电与烧录说明（新手必读）

按下面顺序操作，可避免 90% 的"烧不进去 / 烧完没反应"：

1. **供电**：使用 **5V Type-C** 线连接板子与电脑。V3.0 板载充电与升压电路，但烧录时请保证 USB 能提供稳定 5V。
2. **打开电源开关**：接通后拨到 ON 档；若板子有电源指示/灯组微亮，说明已上电。
3. **USB 插入提醒**：上电前先确认 Type-C 已插到底、线材支持数据传输（部分仅充电线无法识别串口）；若电脑没有出现新 COM 口，先换线/换 USB 口，并检查是否插在了仅充电口。
4. **选择烧录串口**：在烧录工具（或 `idf.py -p COMx`）里选择**芯片对应的串口**（设备管理器 → 端口，ESP32-S3 的 USB-Serial-JTAG 一般显示为 `USB 串行设备 (COMx)`，VID:PID `303A:1001`）；不要选错成蓝牙/其他串口。
5. **进入下载模式**：正常情况下工具会自动复位进下载模式。若烧录失败或一直停在 `Connecting...`，需要**手动下载模式**：按住板子上的 **BOOT** 键不放 → 按一下 **RST** 键 → 松开 BOOT，再点烧录（或重新执行 `idf.py -p COMx flash`）。
6. **烧录完成确认**：烧录完成后，打开 **ATCOM 串口工具**（或 `idf.py -p COMx monitor`），串口参数设为 **115200 8N1**，编码选 **UTF-8**，按 RST 复位后观察启动日志。看到 `ESP-ROM:esp32s3-...`、`xiaozhi` 启动日志以及 `Command: mo si, Text: MOSS, Action: wake` 等关键字，即说明固件启动正常、MOSS 唤醒词已加载。
7. **最后焊排针座子**：确认烧录与串口日志都正常后，再焊排针/座子；避免先焊排针导致插线遮挡、短路或烫伤附近贴片元件。焊完后重新上电复查一次日志。

> 首次烧录或分区表变更（旧版 16MB 通用表 → `16m_550w.csv`）时，建议先整片擦除再烧：
> ```powershell
> idf.py -p COMx erase_flash
> idf.py -p COMx flash monitor
> ```

## 2. 连接板子

1. 用 USB 线连接 550W 板子的 Type-C 口到电脑（5V）；
2. 打开电源开关；装驱动（如未识别）：ESP32-S3 的 USB-Serial-JTAG VID/PID 是 `303A:1001`，Windows 装 ESP-IDF 时通常已装好；
3. 确认串口号：设备管理器 → 端口（COM 和 LPT），或在 ESP-IDF 终端执行：
   ```powershell
   idf.py -p COM3 monitor    # 换成实际 COM 号，能打开说明识别成功
   ```

> 若设备管理器里看不到 ESP32（USB-Serial-JTAG `303A:1001`），先换数据线与 USB 口并确认已上电。若串口存在但 `idf.py` 报 `PermissionError` / 打不开端口，通常是被其他程序占用——例如本机 COM3 曾被 `SSMonitorService` 占用，需释放该串口后再烧录。

## 2.1 烧录

打开桌面 `ESP-IDF v6.1.1.lnk` 快捷方式（已自动 cd 到工程目录），执行：

```powershell
idf.py -p COM3 flash monitor
```

把 `COM3` 换成你的实际串口号。烧录过程会依次写入上表 5 个文件，出现 `Hard resetting via RTS pin` 即完成，随后进入串口监视器。

- 若自动下载模式没触发：按「上电与烧录说明」第 5 步进入手动下载模式（BOOT + RST）；
- 若用图形烧录工具：芯片选 ESP32-S3，模式 DIO / 80MHz / 16MB，按上表地址分别填入 5 个 bin；
- 烧录完成后用 ATCOM（UTF-8）看启动日志确认，再焊排针座子。

## 3. 验证 MOSS 唤醒词

### 3.1 串口日志验证

烧录后重启，串口应出现类似：

```text
I (xxxx) CustomWakeWord: Command: mo si, Text: MOSS, Action: wake
I (xxxx) AFE: Model 0: wn9_hiesp        ← 不应再是纯 WakeNet
I (xxxx) WakeWordCfg: Loaded wake word: MOSS (mo si), threshold=20
I (xxxx) WakeWordCfg: Apply skipped...   ← 若看到这条，说明引擎未启用（见故障排查）
```

看到 `Command: mo si ... Action: wake` 就说明 MOSS 唤醒词已加载。

### 3.2 真机语音验证

对着麦克风清晰说"**莫斯**"（拼音 `mo si` 对应的发音），应触发唤醒（播提示音、进入聆听状态）。

- 喊不醒：把阈值调小（如 12）；
- 误触发多：把阈值调大（如 30）。

### 3.3 后台验证与修改

设备连 WiFi 后，浏览器打开 `http://<设备IP>:8080`，找到「🎙️ 唤醒词设置」卡片：

- 显示引擎应为 `MultiNet 自定义`；
- 可改拼音/显示文本/阈值，点「保存并应用」即时生效；
- 点「恢复默认 MOSS」回到出厂词。

也可直接调 API：

```bash
curl http://<设备IP>:8080/api/wakeword
```

应返回：

```json
{"ok":true,"pinyin":"mo si","display":"MOSS","threshold":20,"applied":true,"engine":"multinet","runtime_changeable":true}
```

## 4. 故障排查

| 现象 | 原因 / 处理 |
|---|---|
| 串口无 `Command: mo si` | `generated_assets.bin` 没烧录，或 `index.json` 未包含 multinet_model；重烧 assets |
| `WakeWordCfg: Apply skipped` | 当前是 WakeNet 固定引擎，需确认 `sdkconfig` 中 `CONFIG_USE_CUSTOM_WAKE_WORD=y` 后重编译 |
| 喊 MOSS 无反应 | 检查麦克风接线、阈值是否过高、发音是否接近"莫斯" |
| 后台改词不生效 | `applied=false` 说明引擎不支持运行时改词，需切 MultiNet 重编译 |
| 烧录找不到 COM 口 | 板子未插 / 驱动未装；确认设备管理器端口列表 |

## 5. 重新编译

若改了源码或配置：

```powershell
idf.py build
```

改了 `admin_page.html` 需先重新生成内嵌页：

```bash
python main/boards/esp-550w/tools/gen_admin_page.py
```

详细信息见 [自定义唤醒词](Wake-Word) 与 [构建与烧录](Build-and-Flash)。完整变更清单与已知限制见 [发布说明](Release-Notes)。
