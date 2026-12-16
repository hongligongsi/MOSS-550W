# 烧录与验证 MOSS 唤醒词

本页给出把带自定义唤醒词的固件烧录到 550W 板子、并验证 MOSS 唤醒词生效的完整步骤。

## 0. 固件产物位置

工程目录：`C:\Users\hongliwang\Desktop\moss\xiaozhi-esp32\build\`

| 文件 | 大小 | 烧录地址 |
|---|---|---|
| `bootloader/bootloader.bin` | 16,544 B | `0x0` |
| `partition_table/partition-table.bin` | 3,072 B | `0x8000` |
| `ota_data_initial.bin` | 8,192 B | `0xd000` |
| `xiaozhi.bin` | 2,677,392 B | `0x20000` |
| `generated_assets.bin` | 2,951,602 B | `0x800000` |

`generated_assets.bin` 内含 `srmodels.bin`（mn7_cn 语音模型，约 2.6MB）和 `index.json`（唤醒词配置：`mo si` → MOSS）。**这个文件必须一起烧录**，否则 MultiNet 引擎找不到模型，MOSS 唤醒词不会生效。

> 本项目用 assets 分区放模型，不用 esp-sr 的 model 分区，所以没有独立的 `srmodels.bin` 文件——它被打进了 `generated_assets.bin`。

## 1. 连接板子

1. 用 USB 线连接 550W 板子的 Type-C 口到电脑；
2. 装驱动（如未识别）：ESP32-S3 的 USB-Serial-JTAG VID/PID 是 `303A:1001`，Windows 装 ESP-IDF 时通常已装好；
3. 确认串口号：设备管理器 → 端口（COM 和 LPT），或在 ESP-IDF 终端执行：
   ```powershell
   idf.py -p COM3 monitor    # 换成实际 COM 号，能打开说明识别成功
   ```

> 当前这台电脑检测不到 ESP32（只看到小米 USB 设备和摄像头），说明板子还没插上。

## 2. 烧录

打开桌面 `ESP-IDF v6.1.1.lnk` 快捷方式（已自动 cd 到工程目录），执行：

```powershell
idf.py -p COM3 flash monitor
```

把 `COM3` 换成你的实际串口号。烧录过程会依次写入上表 5 个文件，出现 `Hard resetting via RTS pin` 即完成，随后进入串口监视器。

如果自动下载模式没触发，烧录时按住板子 BOOT 键，看到进度开始后松开。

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

详细信息见 [自定义唤醒词](Wake-Word) 与 [构建与烧录](Build-and-Flash)。
