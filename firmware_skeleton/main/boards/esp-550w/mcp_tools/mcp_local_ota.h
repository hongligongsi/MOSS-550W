// ============================================================================
// 文件：mcp_tools/mcp_local_ota.h
// 模块：本地 OTA 工具注册声明 + 固件写入会话 API
// 职责：声明 RegisterLocalOtaTools()（3 个本地 OTA 工具）、LocalOtaConfirmBoot()，
//       以及供后台 /api/ota/* 复用的固件写入会话（校验 + esp_ota 写入内核）。
// 依据：反编译 FUN_4201b954 与内嵌 OTA 网页 page1_0x354d2.html。
// 依赖：mcp_server.h；会话 API 仅依赖 C++ 标准库。
// ============================================================================
#ifndef MCP_LOCAL_OTA_H
#define MCP_LOCAL_OTA_H

#include <cstddef>
#include <cstdint>
#include <string>

// 本地 OTA 3 个工具注册（对应反编译 FUN_4201b954；rollback 为复刻扩展）
// http://moss-ota.local，需二次确认，启动会关闭天眼避免端口冲突
void RegisterLocalOtaTools();

// 开机确认：若当前运行在 PENDING_VERIFY 状态的 OTA 分区，标记为有效并取消自动回滚。
// 由板型构造函数在初始化成功后调用；无 OTA 分区或无需确认时为空操作。
void LocalOtaConfirmBoot();

// ============================================================================
// 固件写入会话（单实例）：本地 OTA HTTP 服务与后台 /api/ota/* 共用的校验+写入内核。
// 校验链：镜像头魔数/描述符 → 工程名（板型隔离）→ 版本递增（force 可跳过）→
//         大小 → 整包 SHA256（expected_sha256 非空 64 位时启用）→ esp_ota_end →
//         esp_ota_set_boot_partition。失败返回 false 并给出 HTTP status 与人读 err。
// 流程：Begin（含首块 head 写入）→ Write*（后续数据）→ Finish（终验+切分区）；
//       写入中途失败调用 Abort 释放擦写句柄。g_ctx.ota_active 串行化，防并发写入。
// ============================================================================
struct LocalOtaResult {
    std::string version;       // 镜像内版本号
    std::string project_name;  // 镜像内工程名
    std::string date;          // 镜像编译日期
    std::string time;          // 镜像编译时间
    std::string sha256;        // 实际整包 SHA256（客户端未提供期望值时为空）
    uint32_t address = 0;      // 目标分区偏移
    std::string slot;          // 目标分区名（ota_0 / ota_1）
};

bool LocalOtaSessionBegin(size_t total_size, const uint8_t* head, size_t head_len,
                          bool force, const std::string& expected_sha256,
                          int& status, std::string& err);
bool LocalOtaSessionWrite(const uint8_t* data, size_t len);
bool LocalOtaSessionFinish(int& status, std::string& err, LocalOtaResult& out);
void LocalOtaSessionAbort();

// 会话状态查询：进度（写入中/已写字节/总字节）与最近一次成功写入的镜像版本
bool LocalOtaSessionActive();
void LocalOtaSessionProgress(size_t& written, size_t& total);
void LocalOtaSessionProgress(bool& active, size_t& written, size_t& total);
std::string LocalOtaSessionSlot();
std::string LocalOtaSessionError();
void LocalOtaSessionSetError(const std::string& error);
const char* LocalOtaLastVersion();

#endif // MCP_LOCAL_OTA_H
