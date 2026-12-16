// ============================================================================
// 文件：board_info.h
// 模块：硬件版本检测与板级配置校验
// 职责：读取硬件批次标记（eFuse BLOCK3 / NVS factory），推断硬件版本；启动时校验引脚配置。
// 依据：Roadmap 第六阶段「增加硬件版本检测」「增加配置文件校验」。
// 依赖：esp_efuse.h、nvs.h、config.h、config_validate.h。
// ============================================================================
#ifndef ESP_550W_BOARD_INFO_H
#define ESP_550W_BOARD_INFO_H

#include <string>

// 读取硬件批次标记（出厂写入 eFuse BLOCK3 前 8 字节，回退 NVS factory/board_marker）；
// 未写入时返回空字符串。
std::string ReadBoardMarker();

// 检测硬件版本：默认 ESP550W_HW_VERSION；若批次标记含 V1/V3 则按标记推断
std::string DetectHardwareVersion();

// 启动时校验板级引脚/灯链配置并打印结果；返回 true=通过
bool ValidateAndLogBoardConfig();

#endif // ESP_550W_BOARD_INFO_H
