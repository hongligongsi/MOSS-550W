// ============================================================================
// 文件：person_tracker.h
// 模块：人形追踪 —— 卡尔曼跟踪（目标锁定与平滑）
// 职责：把每帧的检测框关联成稳定轨迹，用 2D 卡尔曼滤波平滑并预测目标中心，
//       处理短暂遮挡（出口缓冲区），输出给 PID 控制器一个稳定的目标位置。
// 依据：经典 SORT 跟踪思想（检测框中心关联 + 卡尔曼预测），针对单云台简化。
// 依赖：仅标准 C++（不引入 OpenCV），可在 ESP32-S3 上运行。
// ============================================================================
#ifndef PERSON_TRACKER_H
#define PERSON_TRACKER_H

#include "person_detector.h"
#include <cstdint>

// ---- 跟踪输出：平滑/预测后的目标中心（归一化 [0,1]）+ 轨迹健康度 ----
struct TrackResult {
    float cx, cy;        // 目标中心（归一化）
    float vx, vy;        // 预测速度（归一化/帧），供前馈控制
    bool  valid;         // 是否有有效目标
    int   track_id;      // 当前轨迹 ID
    int   missed;        // 连续丢失帧数
    float box_w, box_h;  // 目标框尺寸（归一化），用于选大目标
};

// ============================================================================
// PersonTracker —— 单目标卡尔曼跟踪器
// ----------------------------------------------------------------------------
// 为什么单目标：云台只有一个朝向，只能追一个人。多目标时用"最大框优先 +
// 距离最近"策略选定主目标，避免画面里多人时云台来回跳。
//
// 卡尔曼模型（2D 恒定速度）：
//   状态 x = [cx, cy, vx, vy]
//   预测 cx' = cx + vx, cy' = cy + vy（每帧）
//   观测 = 检测框中心；用简单增益融合（见 .cc 注释），避免矩阵库依赖。
//
// 出口缓冲区：目标连续 TRACK_MISS_MAX 帧未被检测到才判定丢失，
// 期间用预测位置继续输出，遮住/转身瞬间云台不会乱转。
// ============================================================================
class PersonTracker {
public:
    PersonTracker();

    // 喂入一帧检测结果，返回平滑/预测后的跟踪目标。
    // boxes：本帧 PersonDetector 输出（可为空）。
    TrackResult Update(const std::vector<PersonBox>& boxes);

    // 复位轨迹（切换目标/重启追踪时调用）
    void Reset();

    // 读取配置（运行时可调）
    void SetAssocMaxDist(float d) { assoc_max_dist_ = d; }
    void SetMissMax(int n) { miss_max_ = n; }

private:
    // 轨迹状态
    bool  active_ = false;     // 是否有活动轨迹
    int   id_ = 0;             // 当前轨迹 ID（每次新建自增）
    int   missed_ = 0;         // 连续丢失帧数
    float cx_ = 0.5f, cy_ = 0.5f;   // 滤波后的中心
    float vx_ = 0.0f, vy_ = 0.0f;   // 速度估计
    float box_w_ = 0.f, box_h_ = 0.f;

    // 配置（来自 config.h，可运行时覆盖）
    float assoc_max_dist_;
    int   miss_max_;

    // 从候选框中选主目标：优先"与预测位置最近"，其次框更大者。
    // 返回 boxes 中最佳索引，空则 -1。
    int PickBest(const std::vector<PersonBox>& boxes);
};

#endif // PERSON_TRACKER_H
