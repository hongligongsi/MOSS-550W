// ============================================================================
// 文件：camera_config.cc
// 模块：摄像头可配置参数实现
// 职责：NVS 读写（命名空间 moss_cam，键 res/fps/quality）、JSON 输出、应用到 Ov2640Camera。
// 依赖：camera_config.h、camera_ov2640.h、nvs.h、esp_log.h。
// 注意：NVS 值读写失败时静默保持默认，不阻断启动。
// ============================================================================
#include "camera_config.h"
#include "camera_ov2640.h"

#include <esp_log.h>
#include <nvs.h>

#include <cstdio>

#define TAG "CameraConfig"

namespace {
constexpr const char* kNs = "moss_cam";
constexpr const char* kKeyRes = "res";
constexpr const char* kKeyFps = "fps";
constexpr const char* kKeyQuality = "quality";
Ov2640Camera* g_camera_instance = nullptr;
}

void RegisterCameraInstance(Ov2640Camera* camera) {
    g_camera_instance = camera;
}

CameraConfig& CameraConfig::GetInstance() {
    static CameraConfig instance;
    return instance;
}

void CameraConfig::Load() {
    if (loaded_) return;
    LoadFromNvs();
    loaded_ = true;
    ESP_LOGI(TAG, "camera config: res=%s fps=%d quality=%d",
             camera_limits::ResolutionName(settings_.resolution),
             settings_.fps, settings_.quality);
}

void CameraConfig::LoadFromNvs() {
    nvs_handle_t handle;
    if (nvs_open(kNs, NVS_READONLY, &handle) != ESP_OK) return;

    uint8_t res = 0, fps = 0, quality = 0;
    if (nvs_get_u8(handle, kKeyRes, &res) == ESP_OK) settings_.resolution = res;
    if (nvs_get_u8(handle, kKeyFps, &fps) == ESP_OK) settings_.fps = fps;
    if (nvs_get_u8(handle, kKeyQuality, &quality) == ESP_OK) settings_.quality = quality;
    nvs_close(handle);

    settings_ = camera_limits::Clamp(settings_);
}

bool CameraConfig::SaveToNvs() {
    nvs_handle_t handle;
    if (nvs_open(kNs, NVS_READWRITE, &handle) != ESP_OK) {
        ESP_LOGW(TAG, "NVS open failed, camera settings not persisted");
        return false;
    }
    nvs_set_u8(handle, kKeyRes, static_cast<uint8_t>(settings_.resolution));
    nvs_set_u8(handle, kKeyFps, static_cast<uint8_t>(settings_.fps));
    nvs_set_u8(handle, kKeyQuality, static_cast<uint8_t>(settings_.quality));
    esp_err_t err = nvs_commit(handle);
    nvs_close(handle);
    return err == ESP_OK;
}

bool CameraConfig::SetResolution(int resolution) {
    camera_limits::Settings s = settings_;
    s.resolution = resolution;
    return Update(s);
}

bool CameraConfig::SetFps(int fps) {
    camera_limits::Settings s = settings_;
    s.fps = fps;
    return Update(s);
}

bool CameraConfig::SetQuality(int quality) {
    camera_limits::Settings s = settings_;
    s.quality = quality;
    return Update(s);
}

bool CameraConfig::Update(const camera_limits::Settings& settings) {
    settings_ = camera_limits::Clamp(settings);
    return SaveToNvs();
}

std::string CameraConfig::ToJson() const {
    char buf[160];
    snprintf(buf, sizeof(buf),
             "{\"resolution\":\"%s\",\"width\":%d,\"height\":%d,\"fps\":%d,\"quality\":%d}",
             camera_limits::ResolutionName(settings_.resolution),
             camera_limits::ResolutionWidth(settings_.resolution),
             camera_limits::ResolutionHeight(settings_.resolution),
             settings_.fps, settings_.quality);
    return std::string(buf);
}

bool CameraConfig::ApplyTo(Ov2640Camera& camera) {
    bool ok = camera.SetResolution(settings_.resolution);
    ok = camera.SetQuality(settings_.quality) && ok;
    return ok;
}

bool CameraConfig::ApplyToCurrent() {
    if (g_camera_instance == nullptr) return false;
    return ApplyTo(*g_camera_instance);
}
