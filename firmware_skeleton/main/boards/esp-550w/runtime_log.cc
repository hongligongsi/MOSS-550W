// ============================================================================
// 文件：runtime_log.cc
// 模块：设备运行日志环形缓冲实现
// 职责：通过 esp_log_set_vprintf 钩子捕获所有 esp_log 输出，存入定长环形缓冲，
//       再由 REST API 以 JSON 形式吐给后台"日志查看"面板。
// 设计要点：
//   1) 钩子回调运行在产生日志的任意任务上下文，可能并发 -> 用 std::mutex 保护；
//   2) 回调内禁止 ESP_LOG*（会递归），也避免 malloc 过多 -> 定长 char 数组；
//   3) 保留原始格式行，前端按首字符解析级别；同时字段化 tag/msg 便于过滤；
//   4) 每条带自增 seq 与开机毫秒时间戳，支持增量轮询（since_seq）与级别过滤。
// 内存：64 条 × 192 字节 ≈ 12KB 静态 RAM，对 N16R8（8MB PSRAM）无压力。
// ============================================================================
#include "runtime_log.h"

#include <esp_log_write.h>   // IDF v6：esp_log_set_vprintf 在此头，不在 esp_log.h
#include <esp_timer.h>       // esp_timer_get_time：开机毫秒时间戳
#include <cJSON.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace {

// 环形缓冲容量与单条文本长度（超出截断，保证内存恒定）
constexpr int kMaxEntries = 64;
constexpr size_t kLineMax = 192;

// 级别映射：把日志首字符 V/D/I/W/E 映射为数字 0..4，便于前端按阈值过滤。
// 未知首字符归为 I(2)，避免有效日志被过滤掉。
int LevelFromChar(char c) {
    switch (c) {
        case 'V': return 0;
        case 'D': return 1;
        case 'I': return 2;
        case 'W': return 3;
        case 'E': return 4;
        default:  return 2;
    }
}

struct Entry {
    int seq = 0;              // 自增序号，前端增量轮询用
    int64_t uptime_ms = 0;    // 开机毫秒
    int level = 2;            // 0=V 1=D 2=I 3=W 4=E
    char tag[32] = {};        // 日志 tag（从 "I (123) tag: msg" 解析）
    char line[kLineMax] = {}; // 原始格式整行（前端直接展示）
};

Entry g_entries[kMaxEntries];
int g_head = 0;          // 下一个写入位置
int g_count = 0;         // 当前有效条数
int g_seq = 0;           // 全局自增序号
bool g_installed = false;

std::mutex g_mutex;
vprintf_like_t g_prev_vprintf = nullptr;  // 保存原回调，卸载时恢复（当前不卸载，留作扩展）

// 从 ESP-IDF 格式行中解析 tag：
//   典型格式 "I (1234) admin_server: message"
//   也可能带颜色控制字符（宿主端才会加，设备端一般无），跳过即可。
void ParseTag(const char* line, char* tag_out, size_t tag_size) {
    tag_out[0] = '\0';
    // 找 ") " 之后的 token，直到 ':' 为止
    const char* p = std::strstr(line, ") ");
    if (p == nullptr) return;
    p += 2;
    const char* colon = std::strchr(p, ':');
    size_t n = (colon != nullptr) ? static_cast<size_t>(colon - p) : 0;
    if (n == 0 || n >= tag_size) n = tag_size - 1;
    std::memcpy(tag_out, p, n);
    tag_out[n] = '\0';
}

// vprintf 钩子：ESP-IDF 所有 esp_log_xxx 最终都调用这里。
// 注意：必须把日志继续转发给原回调，否则串口输出会消失（我们只做旁路采集）。
int CaptureVprintf(const char* format, va_list args) {
    // 1) 先格式化到临时缓冲
    char line[kLineMax];
    va_list copy;
    va_copy(copy, args);
    int written = vsnprintf(line, sizeof(line), format, copy);
    va_end(copy);

    {
        std::lock_guard<std::mutex> lock(g_mutex);
        Entry& e = g_entries[g_head];
        e.seq = ++g_seq;
        e.uptime_ms = esp_timer_get_time() / 1000;
        e.level = LevelFromChar(line[0]);
        // vsnprintf 可能返回实际长度（>缓冲），此时内容已被截断，安全
        size_t n = (written > 0) ? std::strlen(line) : 0;
        if (n >= kLineMax) n = kLineMax - 1;
        line[n] = '\0';
        std::memcpy(e.line, line, n + 1);
        ParseTag(e.line, e.tag, sizeof(e.tag));

        g_head = (g_head + 1) % kMaxEntries;
        if (g_count < kMaxEntries) ++g_count;
    }

    // 2) 转发给原回调，保持串口输出不变
    if (g_prev_vprintf != nullptr) {
        return g_prev_vprintf(format, args);
    }
    return written;
}

}  // namespace

int RuntimeLogInit() {
    if (g_installed) return 0;
    g_prev_vprintf = esp_log_set_vprintf(CaptureVprintf);
    g_installed = (g_prev_vprintf != CaptureVprintf);
    return g_installed ? 0 : -1;
}

std::string RuntimeLogToJson(int since_seq, int max_count, int level_min) {
    std::lock_guard<std::mutex> lock(g_mutex);
    cJSON* arr = cJSON_CreateArray();

    int emitted = 0;
    // 从最新往旧遍历（head-1 开始），天然满足"最新在前"
    for (int i = 0; i < g_count; ++i) {
        int idx = (g_head - 1 - i + kMaxEntries * 2) % kMaxEntries;
        const Entry& e = g_entries[idx];
        if (e.seq <= since_seq) continue;              // 增量：跳过已读
        if (level_min >= 0 && e.level < level_min) continue;  // 级别过滤
        if (max_count > 0 && emitted >= max_count) break;

        cJSON* item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "seq", e.seq);
        cJSON_AddNumberToObject(item, "t", static_cast<double>(e.uptime_ms));
        cJSON_AddNumberToObject(item, "lvl", e.level);
        cJSON_AddStringToObject(item, "tag", e.tag);
        cJSON_AddStringToObject(item, "msg", e.line);
        cJSON_AddItemToArray(arr, item);
        ++emitted;
    }

    char* text = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    std::string out = (text != nullptr) ? text : "[]";
    if (text != nullptr) cJSON_free(text);
    return out;
}

void RuntimeLogClear() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_head = 0;
    g_count = 0;
    // 不清零 g_seq：避免客户端增量轮询因 seq 回退而漏读/重复
}

int RuntimeLogCount() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_count;
}

int RuntimeLogLatestSeq() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_seq;
}
