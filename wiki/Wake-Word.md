# 自定义唤醒词

本项目默认唤醒词为 **MOSS**（拼音 `mo si`），并且可以通过 Web 后台或 MCP 工具在运行时修改，无需重新编译。

## 1. 两种唤醒引擎（先理解限制）

小智框架的唤醒词有两套实现，能力差别很大：

| 引擎 | 唤醒词能否运行时修改 | 说明 |
|---|---|---|
| **WakeNet 固定模型** | ❌ 不能 | 词烧死在模型文件里（如 `wn9_hiesp` 的 "Hi,ESP"），要换词只能换模型重编译 |
| **MultiNet 命令词** | ✅ 可以 | 唤醒词是注册进去的命令词，可随时用 `esp_mn_commands_clear/add/update` 改写 |

原版 V2.1 固件更新日志里写的「唤醒词识别模型为 `mn7_cn`」，就是 MultiNet 方案。本项目已切换到它。

> 如果你的固件仍显示引擎为 `wakenet-fixed`，说明当前编译未启用自定义引擎，运行时改词不会生效——需按第 5 节切换并重新编译。

## 2. 默认配置

- 引擎：`CONFIG_USE_CUSTOM_WAKE_WORD=y`
- 模型：`CONFIG_SR_MN_CN_MULTINET7_QUANT=y`（`mn7_cn`，约 2.6MB，独立烧录到 model 分区，不占 app 空间）
- 唤醒词拼音：`mo si`（即 MOSS）
- 显示文本：`MOSS`
- 灵敏度阈值：`20`（1-99，越小越灵敏）

## 3. 修改唤醒词

### 方式一：Web 后台

打开设备后台 `http://<设备IP>:8080`，找到「🎙️ 唤醒词设置」卡片：

- **唤醒词拼音**：空格分隔的拼音，例如 `ni hao moss`、`xiao zhi`；
- **显示文本**：唤醒后播报/显示为的内容；
- **灵敏度阈值**：误触发多就调大（如 30），喊不醒就调小（如 12）；
- 点「保存并应用」即时生效，点「恢复默认 MOSS」回到出厂词。

### 方式二：REST API

```text
GET  /api/wakeword
POST /api/wakeword   body: {"pinyin":"mo si","display":"MOSS","threshold":20}
POST /api/wakeword   body: {"reset":true}
```

`GET` 返回：

```json
{
  "ok": true,
  "pinyin": "mo si",
  "display": "MOSS",
  "threshold": 20,
  "applied": true,
  "engine": "multinet",
  "runtime_changeable": true
}
```

`POST` 的 `applied` 字段表示是否已在引擎即时生效；若为 `false`，说明当前是固定引擎，配置已存 NVS 但需切换 MultiNet 才生效。

### 方式三：MCP 工具

大模型可调用 `self.system.set_wake_word`：

| 参数 | 说明 | 默认 |
|---|---|---|
| `pinyin` | 拼音（空格分隔） | `mo si` |
| `display` | 显示文本 | `MOSS` |
| `threshold` | 灵敏度 1-99 | `20` |

## 4. 拼音写法规则

MultiNet 用拼音识别，不是汉字也不是英文：

| 想要的唤醒词 | 填写的拼音 |
|---|---|
| MOSS | `mo si` |
| 你好 MOSS | `ni hao mo si` |
| 小智小智 | `xiao zhi xiao zhi` |
| 贾维斯 | `jia wei si` |

拼音之间用空格分隔，全部小写，不要声调。改完建议真机多喊几次验证，必要时微调阈值。

## 5. 持久化与开机恢复

配置保存在 NVS 命名空间 `moss_ww`，掉电不丢。开机后 Audio 引擎就绪时（约 3 秒）会自动把保存的唤醒词应用到引擎。

## 6. 如何切换到自定义引擎（如需重新编译）

板型 `config.json` 的 `sdkconfig_append` 已包含切换项：

```text
CONFIG_USE_AFE_WAKE_WORD=n
CONFIG_USE_CUSTOM_WAKE_WORD=y
CONFIG_SR_WN_WN9_HIESP=n
CONFIG_SR_MN_CN_NONE=n
CONFIG_SR_MN_CN_MULTINET7_QUANT=y
CONFIG_CUSTOM_WAKE_WORD="mo si"
CONFIG_CUSTOM_WAKE_WORD_DISPLAY="MOSS"
CONFIG_CUSTOM_WAKE_WORD_THRESHOLD=20
```

烧录时除了 `xiaozhi.bin`，**必须同时烧录 `srmodels.bin`**（含 mn7 模型），否则 MultiNet 引擎初始化失败会回退。

> 注意：直接 `idf.py build` 不会自动读取 `config.json` 的 `sdkconfig_append`（那是 `scripts/build.py` 用的）。本项目的 `sdkconfig` 已手工写入上述配置。若重新生成 sdkconfig，需确保这些项被保留。

## 7. 上游框架改动说明

运行时改词需要在小智上游框架的几个核心文件增加转发接口（`AudioEngine` → `AudioService` → `AfeAudioEngine` → `CustomWakeWord`）。这些改动位于本地编译工程 `xiaozhi-esp32/`，不属于本仓库的板型骨架，具体见 `firmware_skeleton/patches/` 下的说明。升级上游框架时需重新应用这些改动。
