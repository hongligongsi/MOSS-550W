// ============================================================================
// 文件：mcp_tools/mcp_local_ota.h
// 模块：本地 OTA 工具注册声明
// 职责：声明 RegisterLocalOtaTools()，注册 3 个本地 OTA 工具。
// 依据：反编译 FUN_4201b954 与内嵌 OTA 网页 page1_0x354d2.html。
// 依赖：mcp_server.h。
// ============================================================================
#ifndef MCP_LOCAL_OTA_H
#define MCP_LOCAL_OTA_H

// 本地 OTA 3 个工具注册（对应反编译 FUN_4201b954；rollback 为复刻扩展）
// http://moss-ota.local，需二次确认，启动会关闭天眼避免端口冲突
void RegisterLocalOtaTools();

// 开机确认：若当前运行在 PENDING_VERIFY 状态的 OTA 分区，标记为有效并取消自动回滚。
// 由板型构造函数在初始化成功后调用；无 OTA 分区或无需确认时为空操作。
void LocalOtaConfirmBoot();

#endif // MCP_LOCAL_OTA_H
