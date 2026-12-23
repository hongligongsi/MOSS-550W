// ============================================================================
// 文件：mcp_log.cc
// 模块：MCP 工具调用日志实现
// 职责：64 条定长环形缓冲 + 互斥锁；时间戳使用 esp_timer 微秒转毫秒（开机计时）；
//       记录成功标记与耗时，便于定位慢调用和失败调用。
//       容量与文档 wiki/Logs-and-Status.md 及另外两块日志缓冲保持一致。
// 依赖：mcp_log.h、esp_timer.h、freertos/FreeRTOS.h、cJSON.h。
// ============================================================================
#include "mcp_log.h"

#include <esp_timer.h>
#include <cJSON.h>

#include <cstdio>
#include <cstring>
#include <mutex>

namespace {
constexpr int kMaxEntries = 64;
constexpr size_t kToolMax = 40;
constexpr size_t kDetailMax = 96;

struct Entry {
    int64_t uptime_ms = 0;
    char tool[kToolMax] = {};
    char detail[kDetailMax] = {};
    bool ok = true;
    int duration_ms = -1;
};

Entry g_entries[kMaxEntries];
int g_head = 0;   // 下一个写入位置
int g_count = 0;
std::mutex g_mutex;

void CopyTruncated(char* dst, size_t dst_size, const std::string& src) {
    size_t n = src.size();
    if (n >= dst_size) n = dst_size - 1;
    if (n > 0) std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}
}  // namespace

int64_t McpUptimeMs() {
    return esp_timer_get_time() / 1000;
}

void McpLogCall(const std::string& tool, const std::string& detail, bool ok, int duration_ms) {
    std::lock_guard<std::mutex> lock(g_mutex);
    Entry& e = g_entries[g_head];
    e.uptime_ms = McpUptimeMs();
    e.ok = ok;
    e.duration_ms = duration_ms;
    CopyTruncated(e.tool, sizeof(e.tool), tool);
    // 单行化：把换行替换为空格，避免日志展示错位
    std::string one_line;
    one_line.reserve(detail.size());
    for (char c : detail) one_line.push_back((c == '\n' || c == '\r') ? ' ' : c);
    CopyTruncated(e.detail, sizeof(e.detail), one_line);

    g_head = (g_head + 1) % kMaxEntries;
    if (g_count < kMaxEntries) ++g_count;
}

std::string McpLogToJson() {
    std::lock_guard<std::mutex> lock(g_mutex);
    cJSON* arr = cJSON_CreateArray();
    // 最新在前：从 head-1 倒序取 g_count 条
    for (int i = 0; i < g_count; ++i) {
        int idx = (g_head - 1 - i + kMaxEntries * 2) % kMaxEntries;
        const Entry& e = g_entries[idx];
        cJSON* item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "t", static_cast<double>(e.uptime_ms));
        cJSON_AddStringToObject(item, "tool", e.tool);
        cJSON_AddStringToObject(item, "detail", e.detail);
        cJSON_AddBoolToObject(item, "ok", e.ok);
        cJSON_AddNumberToObject(item, "ms", e.duration_ms);
        cJSON_AddItemToArray(arr, item);
    }
    char* text = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    std::string out = text != nullptr ? text : "[]";
    if (text != nullptr) cJSON_free(text);
    return out;
}
