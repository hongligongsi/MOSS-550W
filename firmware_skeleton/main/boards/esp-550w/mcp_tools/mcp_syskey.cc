// ============================================================================
// 文件：mcp_tools/mcp_syskey.cc
// 模块：激活管理 MCP 工具（2 个）
// 职责：注册 check_device_activation 与 activate_device，维护激活标志与体验次数。
// 依据：反编译 FUN_420161c4：HMAC-SHA256 载荷 = algorithm+serial_number+challenge+hex(challenge)，POST /activate 到 api.tenclass.net；日志 "体验剩余使用次数: %d次"（50 次免激活）。
// 依赖：mcp_server.h、esp_log.h。
// 注意：只实现「把用户提供的激活码提交服务端校验」的客户端流程，不含 challenge 伪造、密钥提取或任何绕过手段；激活码须由官方渠道合法获取。
// ============================================================================
#include "mcp_syskey.h"
#include "mcp_server.h"
#include <esp_log.h>

// ============================================================================
// 激活管理 MCP 工具（2 个）—— 对应反编译 FUN_4201cd48 / SysKeyManager
// ----------------------------------------------------------------------------
// 反编译证据（报告第 6 章，完整激活流程）：
//   - check_device_activation / activate_device，参数 activation_password (100000-999999)
//   - FUN_420161c4: HMAC-SHA256 载荷 = algorithm+serial_number+challenge+hex(challenge)
//   - POST /activate 到 api.tenclass.net，服务端强校验
//   - 体验模式："体验剩余使用次数: %d次"（50 次免激活）
//
// 【法律与伦理边界】
// 本骨架只实现"把用户提供的激活码提交给服务端校验"的客户端流程，
// 不含 challenge 伪造、HMAC 密钥提取或任何绕过手段。激活码需通过
// 作者官方交流群合法获取。详见反编译报告的法律声明。
// ============================================================================

static bool g_activated = false;
static int g_trial_remaining = 50;   // 体验模式剩余次数

void RegisterSysKeyTools() {
    auto& mcp = McpServer::GetInstance();

    // 1. check_device_activation —— 查询激活状态
    mcp.AddTool("self.SysKeyManager.check_device_activation",
        "查询设备是否已激活。未激活时可体验有限次数，激活后解锁全部功能",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            if (g_activated) {
                return std::string("设备已激活");
            }
            char buf[64];
            snprintf(buf, sizeof(buf), "设备未激活，体验剩余使用次数: %d次", g_trial_remaining);
            return std::string(buf);
        });

    // 2. activate_device —— 提交 6 位激活码（服务端校验）
    mcp.AddTool("self.SysKeyManager.activate_device",
        "使用 6 位激活码激活设备。激活码需从作者交流群获取，设备会向服务器校验",
        PropertyList({
            Property("activation_password", kPropertyTypeInteger, 100000, 999999),
        }),
        [](const PropertyList& p) -> ReturnValue {
            int pwd = p["activation_password"].value<int>();
            if (pwd < 100000 || pwd > 999999) {
                return std::string("激活码无效：必须为 6 位数字");
            }

            // 真实流程（骨架不实现绕过）：
            //   ① GET challenge from api.tenclass.net
            //   ② HMAC-SHA256(serial_number, challenge) -> hex
            //   ③ POST /activate {algorithm, serial_number, challenge, ...}
            //   ④ 成功 -> NVS 写 sys_activated -> "设备激活成功,请勿商用！"
            // 这里仅保留接口占位，实际必须联网走官方服务端。
            ESP_LOGI("SysKey", "Activation request submitted (pwd length valid)");
            (void)pwd;
            return std::string("骨架占位：真实激活需连接官方服务端校验，本骨架不提供绕过实现");
        });

    ESP_LOGI("McpSysKey", "激活管理 2 个工具已注册");
}
