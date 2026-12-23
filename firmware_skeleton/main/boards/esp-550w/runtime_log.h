// ============================================================================
// 文件：runtime_log.h
// 模块：设备运行日志环形缓冲（捕获 esp_log 串口输出）
// 职责：在后台"日志查看"面板里展示设备真实运行日志（对应串口看到的内容），
//       弥补 HTTP API 无法读取串口日志的空白，便于远程排查配网/IP/初始化问题。
// 依据：ESP-IDF v6 的 esp_log_set_vprintf 声明在 esp_log_write.h，签名不变。
// 容量：64 条环形缓冲；与操作日志、MCP 调用日志共同构成 3 块 64 条缓冲，
//       对外用法见 wiki/Logs-and-Status.md。
// 依赖：仅 C++ 标准库；初始化在 admin_server.cc 的 Start() 中调用一次。
// 注意：钩子回调内禁止再调用 ESP_LOG*，否则会无限递归；所有格式化在回调内完成。
// ============================================================================
#ifndef ESP_550W_RUNTIME_LOG_H
#define ESP_550W_RUNTIME_LOG_H

#include <cstddef>
#include <string>

// 安装 vprintf 钩子，开始捕获后续所有 esp_log 输出。幂等，重复调用无副作用。
// 返回 0 表示成功。首次调用前的日志不会被捕获（启动早期日志无法回溯）。
int RuntimeLogInit();

// 返回 JSON 数组字符串，最新在前：
//   [{"seq":123,"t":12345,"lvl":"I","tag":"admin_server","msg":"..."}, ...]
// 参数：
//   since_seq : 只返回 seq 大于该值的条目，传 0 返回全部；用于增量轮询
//   max_count : 最多返回条数，0 表示不限（内部有上限，防响应过大）
//   level_min : 最低级别（0=V 1=D 2=I 3=W 4=E），传 -1 不过滤
std::string RuntimeLogToJson(int since_seq = 0, int max_count = 0, int level_min = -1);

// 清空当前缓冲（seq 计数不重置，避免客户端增量轮询时混淆）
void RuntimeLogClear();

// 当前已缓冲的条数与最新 seq（供调试/状态展示）
int RuntimeLogCount();
int RuntimeLogLatestSeq();

#endif // ESP_550W_RUNTIME_LOG_H
