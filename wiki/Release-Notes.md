# MOSS 550W 固件发布说明

## 工作区变更：手动 OTA 与构建标识

- 手动 OTA 增加后台文件上传、设备端 HTTP URL 下载、进度/回滚状态与待确认版本回滚入口；上传页支持跨域推送并验证 SHA256。
- OTA 写入统一使用共享校验会话，校验 `MOSS-550W` 镜像名、版本和分区容量。
- `release_build.ps1` 默认使用 `MOSS-550W` 镜像名与 `3.1.0` 版本，可通过 `-FwVersion` 指定新版本。
- OTA 助手默认固件路径修正，并支持 SHA256 与强制同版/降级选项。
- 修复 `release_build.ps1` 镜像头校验：PowerShell 5.1 把 `0xABCD5432` 解析为负 Int32，与 `ToUInt32` 的正数永不相符，导致打包阶段误报「不是有效的 ESP 应用镜像」；改为十六进制字符串比对。

- **版本**：v3.1-moss（2026-12-20 构建，基于 v3.0-moss 的全部后续改动重新打包）
- **代码提交**：以 `806cc4f` 为基准（含 `e45a25d` 镜像工程名 `MOSS-550W` + 版本 `3.1.0` + `X-OTA-Force` 旁路、后台排版优化、主 Logo 与项目看板更新、网页烧录器）
- **编译环境**：ESP-IDF v6.1.1 / ESP32-S3 / 分区表 `partitions/v2/16m_550w.csv`
- **产物**：`xiaozhi.bin` = 0x449030（4,493,360 字节），app 分区剩余 28%；镜像头已核验 `project=MOSS-550W` / `version=3.1.0`
- **发布包**：固件包 `MOSS-550W-v3.1-moss-806cc4f.zip`、源码包 `MOSS-550W-v3.1-moss-source-806cc4f.zip`，已作为 `v3.1-moss` Release 附件发布在本仓库 Releases 页面；本地生成目录 `releases/` 不入库
- **发布包内含网页烧录器**：固件包 zip 除 5 个 bin + `manifest.json` + `FLASH.txt` + 文档外，还带 `web_flasher/` 目录（页面、启动脚本、本地固件缓存）。解压后双击 `web_flasher/start_flasher.bat`，用 Chrome / Edge 打开 `localhost:8765` 即可浏览器直烧，无需安装 ESP-IDF 或 Python 版 esptool；`web_flasher/firmware/` 已缓存同版本 5 个 bin（SHA256 与顶层一致），离线也能载入固件（烧录引擎仍需首次联网从 CDN 加载）
- **本地 OTA**：`ota_host/update.json` 已同步指向 `MOSS-550W-3.1.0.bin`（SHA256 与包内一致）

## 本次发布包含

### 新增功能

- **恢复出厂设置**：后台「系统维护」卡新增按钮，需输入 `FACTORY` 二次确认；按白名单清空 7 个 MOSS 配置命名空间后自动重启。保留 Wi-Fi 配网、云端绑定、出厂信息与运动控制密码，口令回到 `moss-550w`。
- **天眼开启即弹大窗**：点「开启天眼」自动弹出设备端观看页；新增「开启时自动弹大窗」开关，偏好本地记忆。弹窗在点击同步栈中抢占，规避浏览器拦截。
- **三组 HUD 仪表**：Wi-Fi 信号雷达（扫描扇 + 强度弧）、云台双轴刻度罗盘、运行时间 / 堆内存双环表；后端补真实字段 `system.heap_total_kb`，不虚构数据。
- **电量圆形仪表盘**：SVG 环 + 48 格刻度，取 `battery.level / charging / mv` 真实值；后端无电流字段，故不显示瓦数。

### 界面与体验

- 后台卡片重排：**天眼置顶** → 设备状态 → 系统与版本 → 识别（唤醒词 / 人形追踪）→ 控制 → 视觉与系统 → 系统维护。
- 三套界面（后台 / OTA / 配网）统一 MOSS 550W 科幻 HUD 风：深空黑 + 天眼红 + 荧光青，四角括号、细网格、径向光晕。
- 补齐 Apple HIG 细节：44px 触控区、rem 动态字体、语义化标题；修复固定顶栏抖动、卡片等高与手机 / 电脑响应式布局。
- 配网热点改为 `MOSS-550W-XXXX`，默认时区 UTC+8，oTA 页同步换肤。

### 稳定性与底层

- 修复真机首启两处致命问题：板级构造函数提前初始化网络栈（消除 `Invalid mbox` 断言）、为多个 httpd 实例分配唯一控制端口（消除 `EADDRINUSE`）。
- SNTP 自动校时、OLED 表情与信息界面、闭环 PID 云台、双灯链独立控制、MultiNet 自定义唤醒词、MQTT / HA Discovery 均已纳入。

## 烧录产物

| 文件 | 烧录地址 | 说明 |
| --- | --- | --- |
| `bootloader.bin` | `0x0` | Bootloader |
| `partition-table.bin` | `0x8000` | 分区表（16m_550w.csv） |
| `ota_data_initial.bin` | `0xd000` | OTA 初始数据 |
| `xiaozhi.bin` | `0x20000` | 应用固件 |
| `generated_assets.bin` | `0xc00000` | 语音模型 + MOSS 唤醒词（**必须一起烧**） |

完整一键命令见包内 `FLASH.txt`，每个文件的 SHA256 见 `manifest.json`。首次烧录或改过分区表时先 `idf.py erase_flash`。

## 验证状态

- ✅ ESP-IDF v6.1.1 全量编译通过（`BUILD_EXIT=0`），生成上述 5 个产物。
- ✅ 前端静态检查通过：JS 语法、DOM id 引用、弹窗时序、NVS 白名单。
- ✅ 已在编译期发现并修复 `nvs_erase_namespace` API 不存在的问题（改用 `nvs_erase_all`）。
- ⚠️ **尚未烧录真机**：本机 COM3 被 `SSMonitorService` 占用，需先释放串口再执行 `idf.py -p COM3 flash`。因此本次 HUD 仪表、弹窗、恢复出厂等 UI 改动尚未在硬件上实测。

## 已知限制

- 浏览器可能拦截自动弹窗（少数严格设置下）；被拦截时后台会提示改点「直播页」按钮。
- 恢复出厂**不会**清除 Wi-Fi 凭据与云端绑定；如需彻底重配网，请另行擦除对应 NVS 命名空间。
- 后台状态字段在本地静态预览时全为 `—`，这是没有设备后端 `/api/status` 所致；真机托管或填设备 IP 后正常显示。
- 电量仪表不显示瓦数：后端未采集电流，只上报电压与电量百分比。
