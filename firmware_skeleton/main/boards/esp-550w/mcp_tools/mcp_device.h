// ============================================================================
// 文件：mcp_tools/mcp_device.h
// 模块：设备级 MCP 工具声明（屏幕+灯光总开关 / 人脸跟随服务）
// 职责：声明 RegisterDeviceSwitchTools() 与 RegisterFaceFollowTools()，
//       供板级初始化时注册 self.device.set_av 与 self.FaceFollow.* 工具。
// 依据：官方内测更新说明「屏幕 + 灯光总开关」「人脸跟随（PC 回传坐标）」
//       「跟随参数保存到设备、支持恢复出厂」。
// 依赖：mcp_device.cc 对应实现；无其他头依赖。
// 注意：工具名一旦发布勿随意改名，小智云端智能体按名称调用。
// ============================================================================
#ifndef ESP_550W_MCP_DEVICE_H
#define ESP_550W_MCP_DEVICE_H

// 屏幕 + 灯光总开关：self.device.set_av
void RegisterDeviceSwitchTools();

// 人脸跟随：self.FaceFollow.start/stop/get_status/set_params/reset_params
void RegisterFaceFollowTools();

#endif  // ESP_550W_MCP_DEVICE_H
