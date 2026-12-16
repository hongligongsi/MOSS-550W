// ============================================================================
// 文件：person_detector.cc
// 模块：人形追踪 —— 本地 YOLO 行人检测实现
// 依据：esp-dl examples/pedestrian_detect/main/app_main.cpp 的最小可用移植。
// ============================================================================
#include "person_detector.h"
#include "config.h"
#include <esp_log.h>
#include <esp_heap_caps.h>
#include <cstring>
#include <mutex>
#include <new>
#include <algorithm>

// esp-dl 检测 API
#include "pedestrian_detect.hpp"
#include "dl_image_jpeg.hpp"

static const char* TAG = "PersonDetector";

// 全局互斥：守护懒加载与检测器复用（检测器对象非线程安全）
static std::mutex g_detect_mtx;

PersonDetector& PersonDetector::GetInstance() {
    static PersonDetector instance;
    return instance;
}

bool PersonDetector::Initialize() {
    std::lock_guard<std::mutex> lk(g_detect_mtx);
    if (detector_ != nullptr) return true;
    if (init_attempted_) return false;      // 之前失败过，不反复重试
    init_attempted_ = true;

    score_thr_ = TRACK_SCORE_THRESHOLD;

    // 构造即加载模型（FLASH_RODATA 里的 .espdl，零拷贝 mmap）
    auto* det = new (std::nothrow) PedestrianDetect();
    if (det == nullptr) {
        ESP_LOGE(TAG, "Create PedestrianDetect failed (no memory)");
        return false;
    }
    detector_ = det;
    ESP_LOGI(TAG, "PedestrianDetect ready (pico_s8_v1_s3, thr=%.2f)", score_thr_);
    return true;
}

void PersonDetector::SetScoreThreshold(float thr) {
    // 限幅到合理区间，防止误配置导致"全命中"或"全丢弃"
    if (thr < 0.10f) thr = 0.10f;
    if (thr > 0.90f) thr = 0.90f;
    score_thr_ = thr;
}

int PersonDetector::Detect(const uint8_t* jpeg, size_t jpeg_len,
                           std::vector<PersonBox>& boxes) {
    boxes.clear();
    if (detector_ == nullptr || jpeg == nullptr || jpeg_len == 0) return -1;

    std::lock_guard<std::mutex> lk(g_detect_mtx);
    auto* det = static_cast<PedestrianDetect*>(detector_);

    // 1) JPEG → RGB888。esp-dl 的 sw_decode_jpeg 内部用 esp_new_jpeg 硬件解码，
    //    返回的内存需 heap_caps_free（PSRAM 优先）。
    dl::image::jpeg_img_t jimg = {
        .data = const_cast<void*>(static_cast<const void*>(jpeg)),
        .data_len = jpeg_len,
    };
    dl::image::img_t rgb = dl::image::sw_decode_jpeg(
        jimg, dl::image::DL_IMAGE_PIX_TYPE_RGB888);
    if (rgb.data == nullptr) {
        ESP_LOGW(TAG, "JPEG decode failed (len=%u)", (unsigned)jpeg_len);
        return -1;
    }

    uint16_t img_w = rgb.width;
    uint16_t img_h = rgb.height;

    // 2) 推理。run() 返回 detector 内部结果列表的引用，下一帧会被覆盖，
    //    因此必须在本函数内拷贝出需要的字段，不能缓存指针。
    auto& results = det->run(rgb);

    // 3) 按阈值过滤 + 坐标归一化到 [0,1]
    const float inv_w = (img_w > 0) ? (1.0f / img_w) : 0.0f;
    const float inv_h = (img_h > 0) ? (1.0f / img_h) : 0.0f;
    for (const auto& r : results) {
        if (r.score < score_thr_) continue;
        if (r.box.size() < 4) continue;
        PersonBox b;
        b.x1 = r.box[0] * inv_w;
        b.y1 = r.box[1] * inv_h;
        b.x2 = r.box[2] * inv_w;
        b.y2 = r.box[3] * inv_h;
        // 裁剪到画面内，避免异常框污染跟踪
        if (b.x1 < 0) { b.x1 = 0; }
        if (b.x1 > 1) { b.x1 = 1; }
        if (b.y1 < 0) { b.y1 = 0; }
        if (b.y1 > 1) { b.y1 = 1; }
        if (b.x2 < 0) { b.x2 = 0; }
        if (b.x2 > 1) { b.x2 = 1; }
        if (b.y2 < 0) { b.y2 = 0; }
        if (b.y2 > 1) { b.y2 = 1; }
        b.score = r.score;
        boxes.push_back(b);
    }

    // 4) 释放解码缓冲（示例里用 heap_caps_free）
    heap_caps_free(rgb.data);

    // 结果按置信度降序，便于上层优先跟踪最可信的人
    std::sort(boxes.begin(), boxes.end(),
              [](const PersonBox& a, const PersonBox& b) { return a.score > b.score; });
    return (int)boxes.size();
}
