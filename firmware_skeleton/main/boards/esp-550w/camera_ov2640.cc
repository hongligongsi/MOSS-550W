// ============================================================================
// 文件：camera_ov2640.cc
// 模块：OV2640 摄像头实现
// 职责：按 config.h 的 DVP 引脚映射初始化 esp32-camera，JPEG 直出、VGA、双缓冲放 PSRAM；实现抓帧、镜像/翻转与视觉解释入口。
// 依据：《550W电路原理图分析.md》OV2640 DVP 引脚表；N16R8 带 8MB PSRAM （CAMERA_FB_IN_PSRAM）；反编译 self.camera.take_photo 流程。
// 依赖：config.h、esp_camera.h（esp32-camera 组件，由 idf_component.yml 管理）。
// 注意：GetJpegFrame() 与 Explain() 为骨架占位：fb 生命周期需引用计数管理，真实实现要抓帧→base64→POST 视觉理解 URL。
// ============================================================================
#include "camera_ov2640.h"
#include "config.h"
#include <esp_log.h>

#define TAG "Ov2640Camera"

// 说明：本项目依赖 esp32-camera 组件（框架通过 idf_component.yml 管理）。
// 若你的 checkout 未包含该组件，在 main/idf_component.yml 加：
//   esp32-camera:
//     git: https://github.com/espressif/esp32-camera.git
#include <esp_camera.h>

// ---------------------------------------------------------------------------
// 构造函数即完成 esp_camera_init
// 关键配置理由：
//   PIXFORMAT_JPEG  —— 摄像头直出 JPEG，省去 ESP32 软件压缩，便于 MJPEG 推流
//   FRAMESIZE_VGA   —— 640x480，兼顾清晰度与带宽（可换 SVGA/QVGA）
//   fb_count=2      —— 双缓冲，抓帧与推流可并行
//   CAMERA_FB_IN_PSRAM —— N16R8 带 8MB PSRAM，帧缓冲必须放 PSRAM
// 任一引脚来自 config.h 的 DVP 映射，改硬件时只需改 config.h。
// ---------------------------------------------------------------------------
Ov2640Camera::Ov2640Camera(i2c_master_bus_handle_t i2c_bus)
    : i2c_bus_(i2c_bus) {
    camera_config_t config = {};
    config.ledc_channel = LEDC_CHANNEL_0;
    config.ledc_timer = LEDC_TIMER_0;
    config.pin_d0 = CAM_PIN_D0;
    config.pin_d1 = CAM_PIN_D1;
    config.pin_d2 = CAM_PIN_D2;
    config.pin_d3 = CAM_PIN_D3;
    config.pin_d4 = CAM_PIN_D4;
    config.pin_d5 = CAM_PIN_D5;
    config.pin_d6 = CAM_PIN_D6;
    config.pin_d7 = CAM_PIN_D7;
    config.pin_xclk = CAM_PIN_XCLK;
    config.pin_pclk = CAM_PIN_PCLK;
    config.pin_vsync = CAM_PIN_VSYNC;
    config.pin_href = CAM_PIN_HREF;
    config.pin_sscb_sda = CAM_PIN_SCCB_SDA;
    config.pin_sscb_scl = CAM_PIN_SCCB_SCL;
    config.pin_pwdn = CAM_PIN_PWDN;
    config.pin_reset = CAM_PIN_RESET;
    config.xclk_freq_hz = CAM_XCLK_FREQ_HZ;
    config.pixel_format = PIXFORMAT_JPEG;   // JPEG 直出，减轻 ESP32 压缩负担
    config.frame_size = FRAMESIZE_VGA;      // 640x480，可按需调 SVGA/QVGA
    config.jpeg_quality = CAM_JPEG_QUALITY;
    config.fb_count = 2;                    // 双缓冲，配合 PSRAM
    config.fb_location = CAMERA_FB_IN_PSRAM;  // N16R8 有 8MB PSRAM

    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Camera init failed: 0x%x", err);
        return;
    }
    initialized_ = true;
    ESP_LOGI(TAG, "OV2640 init OK, JPEG VGA q=%d", CAM_JPEG_QUALITY);
}

bool Ov2640Camera::Capture() {
    if (!initialized_) return false;
    camera_fb_t* fb = esp_camera_fb_get();
    if (fb == nullptr) {
        ESP_LOGE(TAG, "Capture failed");
        return false;
    }
    // 真实项目会把 fb 交给云端视觉解释或 MJPEG 推流；
    // 骨架里直接归还，避免内存泄漏。
    esp_camera_fb_return(fb);
    return true;
}

bool Ov2640Camera::GetJpegFrame(const uint8_t** data, size_t* len) {
    // 注意：调用方负责在下次抓帧前使用数据（fb 生命周期问题）。
    // 骨架返回空实现，完整实现应维护一个常驻 fb 引用计数。
    (void)data; (void)len;
    return false;
}

bool Ov2640Camera::SetHMirror(bool enabled) {
    if (!initialized_) return false;
    sensor_t* sensor = esp_camera_sensor_get();
    if (sensor == nullptr) return false;
    return sensor->set_hmirror(sensor, enabled) == 0;
}

bool Ov2640Camera::SetVFlip(bool enabled) {
    if (!initialized_) return false;
    sensor_t* sensor = esp_camera_sensor_get();
    if (sensor == nullptr) return false;
    return sensor->set_vflip(sensor, enabled) == 0;
}

std::expected<std::string, std::string>
Ov2640Camera::Explain(const std::string& question) {
    return Explain(question, explain_url_, explain_token_);
}

std::expected<std::string, std::string>
// 视觉解释（反编译 self.camera.take_photo(question) 的工作流程）
// 真实实现：抓一帧 JPEG → base64 → POST 到 explain_url_（云端视觉理解服务）
//           → 把返回文本作为语音回答内容；token 用于鉴权。
// 本骨架只做抓帧可行性检查，返回 unexpected 说明占位，不发起网络请求。
Ov2640Camera::Explain(const std::string& question,
                      const std::string& url, const std::string& token) {
    // 真实实现：抓一帧 JPEG -> base64 -> POST 到视觉理解 URL -> 返回结果。
    // 这正是反编译里 self.camera.take_photo(question) 的工作流程。
    (void)question; (void)url; (void)token;
    if (!Capture()) {
        return std::unexpected(std::string("摄像头抓帧失败"));
    }
    return std::unexpected(std::string("骨架占位：需在真实云端环境下实现视觉解释"));
}
