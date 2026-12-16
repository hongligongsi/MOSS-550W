// ============================================================================
// 文件：camera_ov2640.h
// 模块：OV2640 摄像头声明
// 职责：声明 Ov2640Camera（实现框架 Camera 基类），提供抓帧、镜像/翻转、视觉解释（Explain）等接口。
// 依据：上游 main/boards/common/camera.h 的真实虚函数签名；反编译 self.camera.take_photo(question)、MossStreamServer MJPEG 推流。
// 依赖：框架 Camera 基类、esp32-camera 组件、i2c_master.h。
// 注意：Explain() 返回 std::expected，属 C++23 用法，需 ESP-IDF v6.x 的 GCC 支持。
// ============================================================================
#ifndef CAMERA_OV2640_H
#define CAMERA_OV2640_H

// ============================================================================
// Ov2640Camera —— 实现框架 Camera 基类（main/boards/common/camera.h）
// ----------------------------------------------------------------------------
// 框架 Camera 接口（上游 main 分支实际签名）：
//   virtual void SetExplainUrl(url, token) = 0;
//   virtual bool Capture() = 0;
//   virtual bool SetHMirror(bool) = 0;
//   virtual bool SetVFlip(bool) = 0;
//   virtual bool SetSwapBytes(bool) { return false; }
//   virtual std::expected<std::string, std::string> Explain(question) = 0;
//   virtual std::expected<std::string, std::string> Explain(question,url,token) = 0;
//
// 硬件：OV2640 DVP 8 位并口 + SCCB(I2C)，双 LDO（2.8V AVDD/DOVDD + 1.5V DVDD）
// 反编译：self.camera.take_photo、MossStreamServer（MJPEG 推流）依赖此模块。
// ============================================================================

#include "camera.h"
#include <driver/i2c_master.h>
#include <string>
#include <expected>

class Ov2640Camera : public Camera {
public:
    // 传入 board 已初始化的 I2C 总线句柄（SCCB 复用）
    explicit Ov2640Camera(i2c_master_bus_handle_t i2c_bus);
    virtual ~Ov2640Camera() = default;

    void SetExplainUrl(const std::string& url, const std::string& token) override {
        explain_url_ = url;
        explain_token_ = token;
    }

    bool Capture() override;
    bool SetHMirror(bool enabled) override;
    bool SetVFlip(bool enabled) override;

    std::expected<std::string, std::string> Explain(const std::string& question) override;
    std::expected<std::string, std::string> Explain(
        const std::string& question, const std::string& url,
        const std::string& token) override;

    // MJPEG 单帧抓取（供天眼推流与快照使用）。
    // 内部从 esp32-camera 取得 fb，复制 JPEG 到 jpeg 后立即归还 fb，
    // 调用方无需管理帧缓冲生命周期；返回 false 表示抓帧失败。
    bool GetJpegFrame(std::string& jpeg);

    // 动态调整 JPEG 质量（1~63，数值越小画质越高、体积越大）。
    // 推流时用较低质量换取帧率与带宽，识物/快照时恢复高质量。
    bool SetQuality(int quality);

    // 切换分辨率档位：0=QVGA 1=VGA 2=SVGA 3=HD（见 camera_limits.h）
    bool SetResolution(int resolution);

private:
    i2c_master_bus_handle_t i2c_bus_;
    std::string explain_url_;
    std::string explain_token_;
    bool initialized_ = false;
};

#endif // CAMERA_OV2640_H
