# 人形追踪（本地 YOLO + 卡尔曼 + PID）

本项目实现了**完全本地、不联网**的人形追踪:摄像头检测画面中的行人,云台电机自动转动跟随。默认关闭,通过 Web 后台或 MCP 工具开启。

## 1. 算法链路

追踪是一个闭环,分三段,每段对应一个独立模块:

```
摄像头抓 JPEG 帧
   ↓  person_detector.cc   —— 本地 YOLO 行人检测,输出人体框
   ↓  person_tracker.cc    —— 卡尔曼滤波 + 目标关联,稳定目标中心
   ↓  gimbal_pid.cc        —— PID 把中心误差转成云台角度
   ↓  person_track.cc      —— FreeRTOS 任务串起整条链路
步进电机跟随
```

| 模块 | 职责 | 核心算法 |
|---|---|---|
| `person_detector` | 人在哪 | esp-dl `PedestrianDetect`(pico_s8_v1_s3,int8),JPEG 解码 → 推理 → 阈值过滤 → 坐标归一化 |
| `person_tracker` | 是不是同一个人 | 检测框中心最近邻关联 + 2D 恒定速度卡尔曼 + 出口缓冲区 |
| `gimbal_pid` | 转多少度 | 带死区、积分限幅、微分阻尼的 PID,输出限幅 |
| `person_track` | 调度 | 独立任务周期运行,状态上报后台 |

## 2. 为什么选本地方案

四条可选路线的取舍(本项目选了 B):

| 路线 | 算力 | 精度 | 延迟 | 适用 |
|---|---|---|---|---|
| A 传统视觉(帧差/光流) | 极低 | 低,只认"运动的物体" | 实时 | 无模型时的降级 |
| **B 本地轻量 NN(YOLO)** | 中 | 中高,真认人 | ~150ms/帧 | **本项目** |
| C 云端视觉解释 | 几乎为零 | 高 | 1~12 秒 | 不要求实时 |
| D 外接 AI 协处理器 | 主控零负担 | 高 | 实时 | 需加硬件(SSCMA/K210) |

B 的好处:完全离线、隐私不出设备、响应够快(约 6fps)。代价:占用 CPU 和约 435KB Flash(模型),推理时帧率受限。

## 3. 模型与性能

- **模型**:`pedestrian_detect_pico_s8_v1.espdl`(int8,435KB),来自乐鑫 esp-dl 官方 Model Zoo;
- **加载**:默认 `FLASH_RODATA`,模型直接编进固件,无需分区表或 SD 卡;
- **性能**(ESP32-S3 @240MHz,octal PSRAM,来自官方基准):
  - 预处理 10.6ms + 推理 113.3ms + 后处理 1.1ms ≈ **125ms/帧**
  - 加上 JPEG 解码,实测追踪约 **6~7fps**;
- **依赖**:`espressif/esp-dl ~3.3.14` + `espressif/pedestrian_detect 0.3.4`(见 `main/idf_component.yml`)。

> 与天眼推流共用摄像头:两处抓帧都走"复制 JPEG → 立即归还帧缓冲",不会长期占用 fb。同时开启追踪和推流会分担 CPU,帧率可能下降。

## 4. 开启与关闭

### Web 后台

打开 `http://<设备IP>:8080`,找到「🎯 人形追踪」卡片:

- 点「开启追踪」启动,状态栏显示"搜索中"或"锁定目标 #N";
- 点「关闭追踪」停止;
- 可调 `Kp`(PID 比例)和检测置信度阈值。

### MCP 工具

```text
self.vision.track_person   action=1 开启,0 关闭;可选 kp_x10
```

### REST API

```bash
# 开启
curl -X POST http://<设备IP>:8080/api/track -H 'Content-Type: application/json' -d '{"start":true}'
# 查询状态
curl http://<设备IP>:8080/api/track
# 关闭
curl -X POST http://<设备IP>:8080/api/track -H 'Content-Type: application/json' -d '{"start":false}'
```

## 5. 参数调优(真机必读)

所有参数在 `config.h` 的「人形追踪」段,部分可运行时通过后台调整。

### 检测阈值 `TRACK_SCORE_THRESHOLD`(默认 0.55)

- 误报(把物体当人)多 → 调大(0.65~0.75);
- 漏检(认不出人)多 → 调小(0.45~0.55)。

### PID 参数

| 参数 | 默认 | 作用 | 调整方向 |
|---|---|---|---|
| `TRACK_PID_KP` | 6.0 | 误差越大转得越多 | 追踪太慢→加大;过冲→减小 |
| `TRACK_PID_KD` | 1.5 | 抑制过冲抖动 | 抖动→加大 |
| `TRACK_PID_KI` | 0.0 | 消除稳态误差 | 默认关,步进电机一般不需要 |
| `TRACK_PID_DEADZONE` | 0.06 | 中心 ±6% 内不动作 | 云台老是微调→加大 |

### 跟踪参数

- `TRACK_ASSOC_MAX_DIST`(0.35):目标关联门限,人移动快可调大;
- `TRACK_MISS_MAX`(5):连续 5 帧检测不到才判丢失,遮挡多可调大。

## 6. 轴向与方向校准

PID 输出的角度增量通过 `StepperMotor` 驱动。若真机上云台转向**相反**,在 `gimbal_pid.h` 里改轴向符号:

```cpp
void SetAxisSign(int h, int v);   // 例如水平反向:SetAxisSign(-1, 1)
```

当前只驱动**水平轴**(云台主追踪轴)。要启用垂直轴跟随,在 `person_track.cc` 的 `TrackTask` 里增加对 `out.v_deg` 的电机调用。

## 7. 已知限制

- 只追踪**一个人**(画面里多人时选"最近 + 最大框"的主目标);
- 推理占用 CPU,与语音唤醒/推流并发时可能影响响应;
- 依赖摄像头视野,人走出画面后靠出口缓冲区预测,超出后停止;
- 默认不开机自启(`TRACK_DEFAULT_ENABLED=false`),避免意外占用资源。

## 8. 分区表要求（重要）

启用人形追踪后，固件因加入 esp-dl 推理框架和行人检测模型，体积从约 2.7MB 增至约 4.6MB，
**超过了通用 16MB 分区表的 app 分区（3.96MB）**。本项目提供了专用分区表：

```text
partitions/v2/16m_550w.csv（编译工程）
firmware_skeleton/partitions/16m_550w.csv（骨架副本）
```

调整内容：OTA app 分区从 0x3f0000 扩到 0x5F0000（约 6.2MB），assets 分区从 8MB 缩到 4MB
（`generated_assets.bin` 实际约 2.8MB，足够）。`sdkconfig` 需指向新表：

```text
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions/v2/16m_550w.csv"
CONFIG_PARTITION_TABLE_FILENAME="partitions/v2/16m_550w.csv"
```

`config.json` 的 `sdkconfig_append` 也已同步该配置。改分区表后必须重新烧录分区表：

```bash
idf.py -p COM3 erase_flash    # 首次或分区表变更时建议全擦
idf.py -p COM3 flash monitor
```

> 烧录地址也变了：`xiaozhi.bin` 仍在 `0x20000`，但 `generated_assets.bin` 从 `0x800000`
> 移到了 `0xc00000`（以 idf.py 打印的 flash 命令为准，不要手动写死旧地址）。

## 9. 文件清单

```
firmware_skeleton/main/boards/esp-550w/
├── person_detector.h/.cc   ← YOLO 行人检测
├── person_tracker.h/.cc    ← 卡尔曼跟踪
├── gimbal_pid.h/.cc        ← PID 控制
├── person_track.h/.cc      ← 任务调度总控
├── config.h                ← 全部可调参数
├── admin_server.cc         ← /api/track 路由
├── admin_page.html         ← 追踪控制卡片
└── mcp_tools/mcp_skyeye.cc ← self.vision.track_person 工具
```
