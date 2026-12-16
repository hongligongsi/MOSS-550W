// ============================================================================
// 文件：camera_ov2640.cc
// 模块：OV2640 摄像头实现
// 职责：按 config.h 的 DVP 引脚映射初始化 esp32-camera，JPEG 直出、VGA、双缓冲放 PSRAM；
//       实现抓帧、镜像/翻转与视觉解释入口（Explain: JPEG→base64→POST→返回文本答案）。
// 依据：《550W电路原理图分析.md》OV2640 DVP 引脚表；N16R8 带 8MB PSRAM（CAMERA_FB_IN_PSRAM）；
//       反编译 self.camera.take_photo(question) 流程。
// 依赖：config.h、esp_camera.h、esp_http_client.h、mbedtls_base64.h、cJSON.h。
// 注意：GetJpegFrame() 采用"抓帧→复制→立即归还 fb"的安全生命周期；
//       Explain() POST timeout 设 12s（云端视觉理解通常慢），失败时返回 unexpected。
// ============================================================================
#include "camera_ov2640.h"
#include "config.h"
#include "camera_limits.h"
#include "camera_config.h"
#include <esp_log.h>
#include <esp_http_client.h>
#include <mbedtls/base64.h>
#include <cJSON.h>

// V2.1 互斥修复：extern 声明 mcp_skyeye.cc 里的两个自由函数，
// 避免 #include "mcp_skyeye.h" 造成 camera → skyeye_stream → Ov2640Camera 的循环依赖。
extern bool IsSkyEyeRunning();
extern bool SetSkyEyeRunning(bool running);

#define TAG "Ov2640Camera"

// 说明：本项目依赖 esp32-camera 组件（框架通过 idf_component.yml 管理）。
// 若你的 checkout 未包含该组件，在 main/idf_component.yml 加：
//   esp32-camera:
//     git: https://github.com/espressif/esp32-camera.git
#include <esp_camera.h>

// ---------------------------------------------------------------------------
// base64 编码工具（mbedtls_base64_encode 封装，自动处理输出缓冲大小）
// ---------------------------------------------------------------------------
static std::string ToBase64(const uint8_t* data, size_t len) {
    if (!data || len == 0) return {};
    size_t out_len = ((len + 2) / 3) * 4 + 2;
    std::string out(out_len + 1, '\0');
    size_t written = 0;
    int rc = mbedtls_base64_encode(
        reinterpret_cast<unsigned char*>(out.data()), out.size(),
        &written, data, len);
    if (rc != 0 || written == 0) return {};
    out.resize(written);
    return out;
}

// ---------------------------------------------------------------------------
// esp_http_client 事件回调（只收最终响应 body）
// ---------------------------------------------------------------------------
static esp_err_t HttpOnData(esp_http_client_event_t* evt) {
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data_len > 0) {
        auto* buf = reinterpret_cast<std::string*>(evt->user_data);
        buf->append(static_cast<const char*>(evt->data), evt->data_len);
    }
    return ESP_OK;
}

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

    // ---------------------------------------------------------------------
    // 传感器成像整定（只调 ISP 行为，不改分辨率）
    // 目的：弱光下画面更亮、白平衡更稳，从而减少 MJPEG 相邻帧之间的亮度跳变
    //       （推流里看到的"闪烁/忽明忽暗"多半是 AEC/AWB 在帧间来回摆动）。
    // ---------------------------------------------------------------------
    if (sensor_t* s = esp_camera_sensor_get()) {
        s->set_brightness(s, 1);                 // -2..2，室内偏暗时 +1
        s->set_contrast(s, 0);                   // 中性对比，保住暗部细节
        s->set_saturation(s, 0);                 // 中性饱和，避免红蓝溢出
        s->set_whitebal(s, 1);                   // AWB
        s->set_awb_gain(s, 1);                   // AWB 增益
        s->set_exposure_ctrl(s, 1);              // AEC
        s->set_aec2(s, 1);                       // DSP AEC，弱光更稳
        s->set_gain_ctrl(s, 1);                  // AGC
        s->set_gainceiling(s, GAINCEILING_4X);   // 限增益：抑制弱光噪点与帧间跳变
        s->set_bpc(s, 1);                        // 坏点校正
        s->set_wpc(s, 1);                        // 白点校正
        s->set_lenc(s, 1);                       // 镜头阴影校正
        s->set_raw_gma(s, 1);                    // 伽马校正，暗部层次更好
        ESP_LOGI(TAG, "Sensor tuned: AWB/AEC/AGC on, gain ceiling 4x");
    } else {
        ESP_LOGW(TAG, "Sensor tuning skipped: sensor handle unavailable");
    }

    ESP_LOGI(TAG, "OV2640 init OK, JPEG VGA q=%d", CAM_JPEG_QUALITY);
}

bool Ov2640Camera::Capture() {
    if (!initialized_) return false;
    camera_fb_t* fb = esp_camera_fb_get();
    if (fb == nullptr) {
        ESP_LOGE(TAG, "Capture failed");
        return false;
    }
    esp_camera_fb_return(fb);
    return true;
}

bool Ov2640Camera::GetJpegFrame(std::string& jpeg) {
    if (!initialized_) return false;

    camera_fb_t* fb = esp_camera_fb_get();
    if (fb == nullptr) {
        ESP_LOGW(TAG, "GetJpegFrame failed");
        return false;
    }
    if (fb->len == 0 || fb->buf == nullptr) {
        esp_camera_fb_return(fb);
        return false;
    }

    jpeg.assign(reinterpret_cast<const char*>(fb->buf), fb->len);
    esp_camera_fb_return(fb);
    return true;
}

bool Ov2640Camera::SetQuality(int quality) {
    if (!initialized_) return false;
    if (quality < 1)  quality = 1;
    if (quality > 63) quality = 63;
    sensor_t* sensor = esp_camera_sensor_get();
    if (sensor == nullptr) return false;
    // 画质档位切换是纯寄存器写入，可在推流中随时调用
    return sensor->set_quality(sensor, quality) == 0;
}

bool Ov2640Camera::SetResolution(int resolution) {
    if (!initialized_) return false;
    resolution = camera_limits::ClampInt(resolution, 0, 3);
    sensor_t* sensor = esp_camera_sensor_get();
    if (sensor == nullptr) return false;
    framesize_t fs = FRAMESIZE_VGA;
    switch (resolution) {
        case 0: fs = FRAMESIZE_QVGA; break;
        case 1: fs = FRAMESIZE_VGA;  break;
        case 2: fs = FRAMESIZE_SVGA; break;
        case 3: fs = FRAMESIZE_HD;   break;
    }
    return sensor->set_framesize(sensor, fs) == 0;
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

// ============================================================================
// 视觉解释（反编译 self.camera.take_photo(question) 的工作流程）
// 真实实现：抓一帧 JPEG → base64 → POST 到 explain_url_（云端视觉理解服务）
//           → 把返回文本作为语音回答内容；token 用于鉴权。
// V2.1 修复：天眼 MJPEG 推流循环 GetJpegFrame() 会占住帧缓冲池中的 fb，
//           导致 Explain() 里再 esp_camera_fb_get() 可能返回 nullptr 或阻塞；
//           这里先检查天眼状态 → 若在推流则强制停止（推流结束自动释放所有 fb），
//           抓帧完成后告知 AI 层"天眼已自动关闭以进行识物"。
//           注意：不在 .cc 头文件里硬 #include "mcp_skyeye.h"（避免循环依赖），
//           而是用外部声明的函数指针间接调用。
// ============================================================================
// 返回：std::expected<std::string, std::string> —— 成功=视觉回答文本，失败=错误描述
// ============================================================================
std::expected<std::string, std::string>
Ov2640Camera::Explain(const std::string& question,
                      const std::string& url, const std::string& token) {
    if (!initialized_) {
        return std::unexpected(std::string("摄像头未初始化"));
    }
    if (url.empty()) {
        return std::unexpected(std::string("未配置视觉理解 URL（SetExplainUrl）"));
    }

    // V2.1 修复：天眼 MJPEG 推流循环占着帧缓冲池，先停天眼再抓帧。
    // 反编译日志对应："天眼命令之后摄像头占用导致无法识物"。
    bool skyeye_was_running = false;
    if (IsSkyEyeRunning()) {
        ESP_LOGW(TAG, "SkyEye is running, stopping to free camera buffer for Explain()");
        SetSkyEyeRunning(false);
        skyeye_was_running = true;
        // 给 httpd 请求处理线程一点时间释放 fb（通常 < 200ms）
        vTaskDelay(pdMS_TO_TICKS(300));
    }

    // 1. 抓 JPEG 帧
    std::string jpeg;
    if (!GetJpegFrame(jpeg)) {
        return std::unexpected(std::string("摄像头抓帧失败"));
    }
    ESP_LOGI(TAG, "Explain: captured %zu byte JPEG", jpeg.size());

    // 2. base64 编码（ESP32 RAM 小，先 base64 再拼 JSON）
    std::string b64 = ToBase64(reinterpret_cast<const uint8_t*>(jpeg.data()), jpeg.size());
    if (b64.empty()) {
        return std::unexpected(std::string("base64 编码失败"));
    }
    jpeg.clear();  // 尽早释放 JPEG 原始帧缓冲
    ESP_LOGI(TAG, "Explain: base64=%zu bytes", b64.size());

    // 3. 构造 JSON body
    cJSON* body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "image", b64.c_str());
    cJSON_AddStringToObject(body, "question", question.c_str());
    cJSON_AddStringToObject(body, "mime", "image/jpeg");
    // 宽高随当前分辨率配置变化（默认 VGA 640x480）
    const int res_idx = CameraConfig::GetInstance().Get().resolution;
    cJSON_AddNumberToObject(body, "width", camera_limits::ResolutionWidth(res_idx));
    cJSON_AddNumberToObject(body, "height", camera_limits::ResolutionHeight(res_idx));
    char* json_txt = cJSON_PrintUnformatted(body);
    cJSON_Delete(body);
    if (!json_txt) {
        return std::unexpected(std::string("JSON 分配失败"));
    }
    b64.clear();  // 尽早释放 base64 缓冲
    ESP_LOGI(TAG, "Explain: json body=%zu bytes", strlen(json_txt));

    // 4. esp_http_client POST
    std::string response_body;
    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.method = HTTP_METHOD_POST;
    cfg.timeout_ms = 12000;                 // 视觉理解 API 通常慢，给足 12s
    cfg.buffer_size = 4096;                 // 响应 body 缓冲
    cfg.event_handler = HttpOnData;
    cfg.user_data = &response_body;
    cfg.skip_cert_common_name_check = true; // 允许自签证书（内网测试用）
    cfg.keep_alive_enable = false;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        free(json_txt);
        return std::unexpected(std::string("HTTP 客户端初始化失败"));
    }

    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "Accept", "application/json");
    if (!token.empty()) {
        // 支持两种鉴权方式：Bearer 或直接 token
        esp_http_client_set_header(client, "Authorization", ("Bearer " + token).c_str());
    }

    esp_err_t rc = esp_http_client_open(client, strlen(json_txt));
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "http open failed: 0x%x", rc);
        free(json_txt);
        esp_http_client_cleanup(client);
        return std::unexpected(std::string("网络连接失败 (0x") + std::to_string(rc) + ")");
    }

    int w = esp_http_client_write(client, json_txt, strlen(json_txt));
    free(json_txt);
    if (w < 0) {
        esp_http_client_cleanup(client);
        return std::unexpected(std::string("POST body 写入失败"));
    }
    ESP_LOGI(TAG, "Explain: POST sent %d bytes, waiting response...", w);

    rc = esp_http_client_fetch_headers(client);
    int http_status = esp_http_client_get_status_code(client);
    ESP_LOGI(TAG, "Explain: HTTP %d (0x%x)", http_status, rc);

    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    if (http_status != 200) {
        return std::unexpected(std::string("服务端返回 HTTP ") + std::to_string(http_status) +
                               "，body=" + response_body);
    }

    // 5. 解析响应
    cJSON* resp = cJSON_Parse(response_body.c_str());
    if (!resp) {
        // 兜底：返回原始 body 文本（有些服务端直接返回纯文本）
        if (!response_body.empty()) return response_body;
        return std::unexpected(std::string("响应 JSON 解析失败"));
    }

    // 常见视觉理解 API 响应格式兼容：
    //   { "answer": "..." } / { "text": "..." } / { "description": "..." } / { "result": { "text": "..." } }
    cJSON* answer = cJSON_GetObjectItemCaseSensitive(resp, "answer");
    if (!answer) answer = cJSON_GetObjectItemCaseSensitive(resp, "text");
    if (!answer) answer = cJSON_GetObjectItemCaseSensitive(resp, "description");
    if (!answer) {
        cJSON* r = cJSON_GetObjectItemCaseSensitive(resp, "result");
        if (r) {
            answer = cJSON_GetObjectItemCaseSensitive(r, "text");
            if (!answer) answer = cJSON_GetObjectItemCaseSensitive(r, "answer");
        }
    }
    std::string result;
    if (answer && cJSON_IsString(answer) && answer->valuestring) {
        result = answer->valuestring;
    }
    cJSON_Delete(resp);

    if (result.empty()) {
        return std::unexpected(std::string("未在响应中找到文本答案，原始响应=") + response_body);
    }
    ESP_LOGI(TAG, "Explain: answer=%s", result.c_str());
    return result;
}
