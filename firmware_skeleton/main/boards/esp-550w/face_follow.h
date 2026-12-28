// ============================================================================
// 文件：face_follow.h
// 模块：人脸跟随服务（PC 回传坐标 -> 云台闭环跟随）
// 职责：在 TCP 18180 端口提供设备端跟随服务：
//       1) 设备 -> PC：hello 握手 JSON + 按预览帧率发送 JPEG 帧（长度前缀）；
//       2) PC -> 设备：逐行 JSON 回传人脸中心归一化坐标 / 无效帧 / 参数配置；
//       3) 设备端用 GimbalPid 闭环驱动云台，丢脸达到阈值后缓慢停止并复位；
//       4) 参数持久化到 NVS（moss_face），支持恢复默认与配置版本自动升级。
// 依据：官方内测更新说明「人脸跟随：PC 识别回传坐标，设备端闭环跟随 +
//       多重平滑过渡 + 丢脸 4~10 帧后缓慢停止；参数可保存到设备并恢复出厂」。
// 依赖：face_follow_logic.h、gimbal_pid.h、stepper_motor.h、camera_ov2640.h、
//       FreeRTOS、lwip/sockets、cJSON、nvs。
// 注意：
//   - 与天眼推流/人形追踪互斥（同占摄像头与 CPU），由调用方/ActionGuard 协调；
//   - 协议按行解析：PC 每条 JSON 以 '\n' 结尾；设备帧为一行 JSON 头 + 原始 JPEG + '\n'；
//   - 所有共享状态用原子量或互斥锁保护，Stop() 在 200ms 内退出任务并释放端口。
// ============================================================================
#ifndef ESP_550W_FACE_FOLLOW_H
#define ESP_550W_FACE_FOLLOW_H

#include "camera_ov2640.h"
#include "face_follow_logic.h"
#include "gimbal_pid.h"
#include <esp_err.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

class FaceFollow {
public:
    static FaceFollow& GetInstance();

    // 启动/停止服务（幂等）。启动前需 BindCamera 或通过 Start 传入摄像头。
    // 传 nullptr 时使用 BindCamera 绑定的摄像头。
    void BindCamera(Ov2640Camera* camera) {
        if (!running_.load(std::memory_order_acquire)) camera_ = camera;
    }
    esp_err_t Start(Ov2640Camera* camera = nullptr);
    void Stop();

    bool IsRunning() const { return running_.load(std::memory_order_acquire); }
    bool IsClientConnected() const { return client_connected_.load(std::memory_order_acquire); }
    bool HasFace() const { return has_face_.load(std::memory_order_acquire); }
    int MissedFrames() const { return missed_.load(std::memory_order_acquire); }
    uint16_t GetPort() const { return face_follow_logic::kPort; }

    // 返回 "IP:18180"（PC 端连接地址；mDNS 不可用时直接填该地址）
    std::string GetAccessUrl() const;

    // 状态 JSON（后台 /api/face-follow 与 /api/status 共用）
    std::string BuildStatusJson() const;

    // 参数读写：SetParams 会钳位并写入 NVS，立即生效（下一帧同步到 PID）
    face_follow_logic::Params GetParams() const;
    bool SetParams(const face_follow_logic::Params& params);
    bool ResetParamsToDefault();

private:
    FaceFollow() = default;
    ~FaceFollow() = default;
    FaceFollow(const FaceFollow&) = delete;
    FaceFollow& operator=(const FaceFollow&) = delete;

    static void TaskEntry(void* arg);
    void RunLoop();
    void HandleClient(int fd);
    void ApplyFaceSample(float x, float y, int64_t now_ms);
    void HandleControlLine(const std::string& line);
    void HandleMissed();
    bool SendAll(int fd, const void* data, size_t len);
    bool SendJsonLine(int fd, const char* json);

    void LoadParams();
    void SaveParamsLocked() const;

    Ov2640Camera* camera_ = nullptr;
    std::atomic<bool> running_{false};
    std::atomic<bool> client_connected_{false};
    std::atomic<uint32_t> client_count_total_{0};
    std::atomic<int> missed_{0};
    std::atomic<bool> has_face_{false};
    std::atomic<float> face_x_{0.5f}, face_y_{0.5f};
    std::atomic<float> angle_h_{0.0f}, angle_v_{0.0f};
    std::atomic<float> err_h_{0.0f}, err_v_{0.0f};
    void* task_handle_ = nullptr;      // TaskHandle_t，避免头文件暴露 FreeRTOS
    int listen_fd_ = -1;
    int client_fd_ = -1;
    float origin_h_ = 0.0f, origin_v_ = 0.0f;
    bool origin_valid_ = false;
    int64_t last_ctrl_us_ = 0;      // 上一控制帧时间（计算 dt）
    GimbalPid pid_;                  // 持久 PID 状态（积分/微分跨帧保留）

    mutable std::mutex params_mutex_;
    face_follow_logic::Params params_;
    bool params_loaded_ = false;
};

#endif  // ESP_550W_FACE_FOLLOW_H
