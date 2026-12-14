# 第三方资产与许可证说明

本仓库采用「原创代码 MIT + 第三方资产隔离」的发布方式。**MIT 不覆盖第三方资产**，
任何使用者都应同时遵守对应上游项目的原始条款。

## 1. 本项目原创部分

- 路径：`firmware_skeleton/`、项目作者原创的分析与说明文档
- 协议：MIT
- 版权：`Copyright (c) 2026 MOSS 550W Replication Project contributors`
- 全文：根目录 [`LICENSE`](LICENSE)

这些代码是依据公开接口、硬件学习资料与个人研究重新编写的板型骨架，
不是 MOSS 官方固件源码，也不包含官方激活绕过或密钥提取逻辑。

## 2. 小智 AI 上游：xiaozhi-esp32

| 项目 | 内容 |
|------|------|
| 上游地址 | <https://github.com/78/xiaozhi-esp32> |
| 协议 | MIT |
| 版权行 | Copyright (c) 2025 Shenzhen Xinzhi Future Technology Co., Ltd. |
| 版权行 | Copyright (c) 2025 Project Contributors |
| 本地协议副本 | [`LICENSES/MIT-xiaozhi-esp32.txt`](LICENSES/MIT-xiaozhi-esp32.txt) |

本项目的板型骨架依赖小智框架的 `Board`、`WifiBoard`、`McpServer`、`Led` 等接口。
MIT 允许保留版权与许可声明后合并、修改、分发和再许可。

## 3. 流浪地球 550W（MOSS）官方项目

| 项目 | 内容 |
|------|------|
| 原版页面 | <https://oshwhub.com/zk272761180/wandering-earth-550w> |
| V3.0 页面 | <https://oshwhub.com/zk272761180/v30-wandering-earth-moss550w-xia> |
| 页面作者 | `zk272761180`（以原页面署名为准） |
| 页面声明协议 | **CC BY-NC-ND 3.0** |
| 许可链接 | <https://creativecommons.org/licenses/by-nc-nd/3.0/> |

V3.0 页面顶部字段与正文中的协议标注存在冲突，但正文明确写有
「本项目开源协议为：CC BY-NC-ND 3.0」。在原作者书面澄清前，应按更严格的
ND 条款处理，不能自行解释为可自由修改再发布。

### 3.1 从公开仓库排除的材料

以下材料保留在本地学习目录，但**不纳入公开仓库**，也不受本项目 MIT 许可覆盖：

- `moss_assets/`：官方原理图、PCB/Gerber、BOM、官方固件、反编译伪代码、
  固件内嵌网页、字符串表、原理图渲染图、官方说明文档、电脑端 MCP 结项包等；
- `output/`：使用上述官方素材生成的教程流水与 Word/HTML 成品；
- `流浪地球 550W（MOSS）小智AI生态中枢.zip`：244 MB 官方原始资料包。

排除方式见根目录 `.gitignore`。这些文件只是从 Git 索引移除，**本机文件不会被删除**。

### 3.2 CC BY-NC-ND 3.0 的边界

- **BY**：允许非商业地分享原样副本，但必须署名并给出许可链接；
- **NC**：不得用于商业目的；
- **ND**：不得分享改编、混译或修改后的材料；
- 因此，**不能把官方原理图、Gerber、固件或反编译伪代码改名为 MIT 公开**。

如要公开上述材料或其修改版，请先取得原作者 `zk272761180` 的书面授权。

## 4. 反编译伪代码的特殊说明

`moss_assets/firmware/decompiled/all_pseudocode.c` 等产物是对官方固件二进制进行
反编译得到的转换性材料，原作者没有单独授予再分发或再许可权。因此：

- 这些文件**不属于本仓库的 MIT 开源内容**；
- 已从公开仓库排除；
- 本地保留仅供个人学习、互操作性研究和引用函数地址；
- 任何人不得将其作为自己的源代码发布、销售或重新许可。

## 5. 影视 IP 与名称

「流浪地球」「MOSS」及相关角色、名称、logo 的权利归各自权利人所有。
本项目仅用于个人技术学习与复刻研究，不声称与该 IP 的创作者、原硬件项目作者、
小智 AI 官方或乐鑫存在任何隶属、合作或背书关系。

## 6. 发布前检查清单

- [ ] 公开仓库中不存在 `moss_assets/` 与 `output/`；
- [ ] 公开仓库中不存在官方固件 `.bin`、反编译伪代码、Gerber 或原理图；
- [ ] 保留根目录 `LICENSE`、`NOTICE`、`THIRD_PARTY_NOTICES.md`；
- [ ] 保留 `LICENSES/MIT-xiaozhi-esp32.txt`；
- [ ] README 和项目介绍不声称「所有内容均为 MIT」；
- [ ] 如需商业使用或发布修改版 MOSS 资料，先取得原作者书面授权。

---

本文件是许可边界说明，不构成法律意见。若计划商业发布或大规模再分发，
请咨询专业知识产权律师。
