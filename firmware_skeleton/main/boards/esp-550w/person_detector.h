// ============================================================================
// 文件：person_detector.h
// 模块：人形追踪 —— 本地 YOLO 行人检测
// 职责：封装 esp-dl 的 PedestrianDetect（pico_s8_v1_s3，int8），输入 JPEG 帧，
//       输出归一化的人体检测框列表，供上层跟踪/控制模块消费。
// 依据：esp-dl 官方 pedestrian_detect 组件 API + examples/pedestrian_detect/app_main.cpp。
// 依赖：espressif/esp-dl、espressif/pedestrian_detect（见 main/idf_component.yml）。
// 注意：检测本身线程安全（单例 + 互斥锁），但连续调用会被节流，
//       实际速率由 config.h 的 TRACK_INTERVAL_MS 控制。
// ============================================================================
#ifndef PERSON_DETECTOR_H
#define PERSON_DETECTOR_H

#include <cstdint>
#include <vector>

// ---- 一个检测结果：归一化到 [0,1] 的矩形 + 置信度 ----
struct PersonBox {
    float x1, y1, x2, y2;   // 左上/右下，相对画面宽高的比例
    float score;            // 置信度 0~1
    float cx() const { return (x1 + x2) * 0.5f; }  // 框中心 x（归一化）
    float cy() const { return (y1 + y2) * 0.5f; }  // 框中心 y（归一化）
    float area() const { return (x2 - x1) * (y2 - y1); }
};

// ============================================================================
// PersonDetector —— 行人检测单例
// ----------------------------------------------------------------------------
// 用法：
//   auto& det = PersonDetector::GetInstance();
//   if (det.Initialize()) {                 // 懒加载模型，首次约几十毫秒
//       std::vector<PersonBox> boxes;
//       det.Detect(jpeg_data, jpeg_len, boxes);
//   }
//
// 设计要点：
// - 模型走 FLASH_RODATA，编进固件，无外部依赖；
// - Detect() 内部用 sw_decode_jpeg 把 JPEG 解成 RGB888（8~12ms），
//   再交给 PedestrianDetect::run()，最后按阈值过滤并归一化坐标；
// - 不直接持有摄像头 fb，调用方负责抓帧生命周期（与天眼推流一致）。
// ============================================================================
class PersonDetector {
public:
    static PersonDetector& GetInstance();

    // 懒加载模型并创建检测器；返回 true 表示可用。可重复调用（幂等）。
    bool Initialize();

    // 是否已初始化
    bool IsReady() const { return detector_ != nullptr; }

    // 对一帧 JPEG 做行人检测，结果写入 boxes（清空后追加）。
    // jpeg/jpeg_len：完整 JPEG 字节流（含 SOI/EOI）。
    // 返回检测到的行人数（== boxes.size()）；失败返回 -1。
    int Detect(const uint8_t* jpeg, size_t jpeg_len, std::vector<PersonBox>& boxes);

    // 置信度阈值（运行时可调，0.1~0.9）
    void SetScoreThreshold(float thr);
    float GetScoreThreshold() const { return score_thr_; }

private:
    PersonDetector() = default;
    PersonDetector(const PersonDetector&) = delete;
    PersonDetector& operator=(const PersonDetector&) = delete;

    void* detector_ = nullptr;        // PedestrianDetect*，用 void* 隔离头文件依赖
    float score_thr_ = 0.55f;
    bool init_attempted_ = false;
};

#endif // PERSON_DETECTOR_H
