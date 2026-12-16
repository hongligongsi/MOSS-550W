// ============================================================================
// 文件：camera_config.h
// 模块：摄像头可配置参数（分辨率 / 帧率 / 画质）
// 职责：定义 CameraConfig 单例，负责参数的 NVS 持久化、JSON 序列化与向驱动应用。
// 依据：Roadmap 第二阶段「增加可配置的分辨率、帧率和质量」。
// 依赖：camera_limits.h（纯逻辑边界）、nvs、camera_ov2640.h（仅 ApplyTo 使用）。
// 注意：帧率由天眼推流层按帧间隔实现；分辨率与画质直接写入 OV2640 寄存器。
// ============================================================================
#ifndef ESP_550W_CAMERA_CONFIG_H
#define ESP_550W_CAMERA_CONFIG_H

#include "camera_limits.h"
#include <string>

class Ov2640Camera;

// 注册板型持有的摄像头实例，供 ApplyToCurrent() 使用
void RegisterCameraInstance(Ov2640Camera* camera);

class CameraConfig {
public:
    static CameraConfig& GetInstance();

    // 从 NVS 加载（幂等）；无记录时保持默认值并钳位到合法范围
    void Load();

    const camera_limits::Settings& Get() const { return settings_; }

    // 逐项设置并保存到 NVS；越界值会被钳位
    bool SetResolution(int resolution);
    bool SetFps(int fps);
    bool SetQuality(int quality);
    bool Update(const camera_limits::Settings& settings);

    // 输出 {"resolution":"vga","width":640,"height":480,"fps":10,"quality":16}
    std::string ToJson() const;

    // 把分辨率与画质应用到底层摄像头驱动
    bool ApplyTo(Ov2640Camera& camera);

    // 应用设置到已注册的摄像头实例（板型初始化时注册）
    bool ApplyToCurrent();

private:
    CameraConfig() = default;
    CameraConfig(const CameraConfig&) = delete;
    CameraConfig& operator=(const CameraConfig&) = delete;

    void LoadFromNvs();
    bool SaveToNvs();

    camera_limits::Settings settings_{};
    bool loaded_ = false;
};

#endif // ESP_550W_CAMERA_CONFIG_H
