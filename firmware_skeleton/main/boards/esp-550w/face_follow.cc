// ============================================================================
// 文件：face_follow.cc
// 模块：人脸跟随服务实现（PC 坐标回传 + 设备端闭环云台 + 预览回传）
// ----------------------------------------------------------------------------
// 协议（TCP 18180，逐行 JSON + length-prefixed JPEG；PC 端软件按此实现即可）：
//   设备 -> PC（连接后立即）：
//     {"type":"hello","proto":1,"device":"MOSS-550W","port":18180,"fps":5,"limit_pan":120,"limit_tilt":90}\n
//   设备 -> PC（周期 JPEG 预览）：
//     {"type":"frame","len":12345}\n  + 12345 字节 JPEG 原始数据 + "\n"
//   PC -> 设备（每检测帧一行）：
//     {"x":0.52,"y":0.47}                     人脸中心归一化坐标 [0,1]
//     {"valid":false}                          本帧未检测到人脸（累计丢脸帧）
//     {"type":"config","kp_x100":240,...}      修改并保存跟随参数（字段均为可选）
//     {"type":"config","reset":true}           恢复出厂默认参数
//     {"type":"ping"}                          心跳，设备回 {"type":"pong"}
//   坐标以画面左上角为原点、右下角为 (1,1)；x 向右为正，y 向下为正。
// ============================================================================
#include "face_follow.h"
#include "action_guard.h"
#include "config.h"
#include "person_track.h"
#include "skyeye_stream.h"
#include "stepper_motor.h"

#include <esp_log.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lwip/sockets.h>
#include <nvs.h>

#include <cJSON.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>

#define TAG "FaceFollow"

namespace {
constexpr const char* kNs = "moss_face";
constexpr const char* kKeyStore = "store";
constexpr uint32_t kStoreMagic = 0x4D4F5353u;   // "MOSS"
// NVS 持久化结构：magic + 配置版本 + 参数；版本变化时自动重置为新的定稿默认值
struct FaceStore {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    face_follow_logic::Params params;
};
constexpr const char* kActionOwner = "face_follow";
}  // namespace

FaceFollow& FaceFollow::GetInstance() {
    static FaceFollow instance;
    return instance;
}

// ============================================================================
// 参数存取
// ============================================================================
void FaceFollow::LoadParams() {
    std::lock_guard<std::mutex> lock(params_mutex_);
    if (params_loaded_) return;
    params_ = face_follow_logic::Defaults();
    nvs_handle_t h;
    bool need_save = true;
    if (nvs_open(kNs, NVS_READONLY, &h) == ESP_OK) {
        FaceStore st{};
        size_t len = sizeof(st);
        if (nvs_get_blob(h, kKeyStore, &st, &len) == ESP_OK && len == sizeof(st) &&
            st.magic == kStoreMagic && st.version == face_follow_logic::kConfigVersion) {
            params_ = face_follow_logic::Clamp(st.params);
            need_save = false;
            ESP_LOGI(TAG, "params loaded (v%u): kp=%.2f kd=%.2f lost=%d fps=%d",
                     static_cast<unsigned>(st.version), params_.kp, params_.kd,
                     params_.lost_frames, params_.preview_fps);
        } else {
            ESP_LOGI(TAG, "params version changed or missing -> reset to v%d defaults",
                     face_follow_logic::kConfigVersion);
        }
        nvs_close(h);
    }
    params_loaded_ = true;
    if (need_save) SaveParamsLocked();
}

void FaceFollow::SaveParamsLocked() const {
    nvs_handle_t h;
    if (nvs_open(kNs, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGW(TAG, "NVS open failed, params not persisted");
        return;
    }
    FaceStore st{};
    st.magic = kStoreMagic;
    st.version = face_follow_logic::kConfigVersion;
    st.reserved = 0;
    st.params = params_;
    if (nvs_set_blob(h, kKeyStore, &st, sizeof(st)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

face_follow_logic::Params FaceFollow::GetParams() const {
    // 未加载时先读取 NVS（GetParams 可能在 Start 前被后台调用）
    const_cast<FaceFollow*>(this)->LoadParams();
    std::lock_guard<std::mutex> lock(params_mutex_);
    return params_;
}

bool FaceFollow::SetParams(const face_follow_logic::Params& params) {
    LoadParams();
    std::lock_guard<std::mutex> lock(params_mutex_);
    params_ = face_follow_logic::Clamp(params);
    SaveParamsLocked();
    return true;
}

bool FaceFollow::ResetParamsToDefault() {
    return SetParams(face_follow_logic::Defaults());
}

// ============================================================================
// 启动 / 停止
// ============================================================================
esp_err_t FaceFollow::Start(Ov2640Camera* camera) {
    if (running_.load(std::memory_order_acquire)) return ESP_OK;
    if (camera != nullptr) camera_ = camera;   // 显式传入优先；否则沿用 BindCamera 绑定
    if (camera_ == nullptr) return ESP_ERR_INVALID_ARG;
    // 互斥检查：天眼推流 / 人形追踪占用摄像头与算力时拒绝启动
    if (SkyEyeStreamServer::GetInstance().IsRunning()) {
        ESP_LOGW(TAG, "cannot start: skyeye is running");
        return ESP_ERR_INVALID_STATE;
    }
    if (PersonTrack::GetInstance().IsRunning()) {
        ESP_LOGW(TAG, "cannot start: person tracking is running");
        return ESP_ERR_INVALID_STATE;
    }
    if (!ActionGuard::GetInstance().Acquire(kActionOwner)) {
        ESP_LOGW(TAG, "cannot start: exclusive action '%s' is running",
                 ActionGuard::GetInstance().Owner().c_str());
        return ESP_ERR_INVALID_STATE;
    }

    camera_ = camera;
    LoadParams();
    pid_.Reset();
    last_ctrl_us_ = 0;
    missed_.store(0);
    has_face_.store(false);
    client_connected_.store(false);
    origin_valid_ = false;
    // 以启动瞬间角度为跟随原点（软限位与遥测均相对该原点）
    StepperMotor::GetInstance().GetAngles(origin_h_, origin_v_);
    origin_valid_ = true;

    running_.store(true, std::memory_order_release);
    if (xTaskCreate(TaskEntry, "face_follow", 8192, this, 5,
                    reinterpret_cast<TaskHandle_t*>(&task_handle_)) != pdPASS) {
        running_.store(false);
        camera_ = nullptr;
        ActionGuard::GetInstance().Release(kActionOwner);
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "face follow service starting on port %d", face_follow_logic::kPort);
    return ESP_OK;
}

void FaceFollow::Stop() {
    if (!running_.exchange(false, std::memory_order_acq_rel)) return;
    // 任务最长 200ms 内自行退出并关闭套接字；等待退出避免与天眼/追踪抢摄像头
    for (int i = 0; i < 30 && task_handle_ != nullptr; ++i) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    camera_ = nullptr;
    has_face_.store(false);
    client_connected_.store(false);
    ActionGuard::GetInstance().Release(kActionOwner);
    ESP_LOGI(TAG, "face follow service stopped");
}

std::string FaceFollow::GetAccessUrl() const {
    esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (netif == nullptr) netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    if (netif != nullptr) {
        esp_netif_ip_info_t info{};
        if (esp_netif_get_ip_info(netif, &info) == ESP_OK && info.ip.addr != 0) {
            char buf[40];
            snprintf(buf, sizeof(buf), IPSTR ":%d", IP2STR(&info.ip),
                     face_follow_logic::kPort);
            return std::string(buf);
        }
    }
    return "moss-follow.local:18180";
}

std::string FaceFollow::BuildStatusJson() const {
    const auto p = GetParams();
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "running", IsRunning());
    cJSON_AddBoolToObject(root, "client_connected", client_connected_.load(std::memory_order_acquire));
    cJSON_AddBoolToObject(root, "has_face", has_face_.load(std::memory_order_acquire));
    cJSON_AddNumberToObject(root, "missed", missed_.load(std::memory_order_acquire));
    cJSON_AddNumberToObject(root, "port", face_follow_logic::kPort);
    cJSON_AddStringToObject(root, "url", GetAccessUrl().c_str());
    cJSON_AddNumberToObject(root, "angle_h", angle_h_.load(std::memory_order_acquire));
    cJSON_AddNumberToObject(root, "angle_v", angle_v_.load(std::memory_order_acquire));
    cJSON_AddNumberToObject(root, "err_h", err_h_.load(std::memory_order_acquire));
    cJSON_AddNumberToObject(root, "err_v", err_v_.load(std::memory_order_acquire));
    cJSON_AddNumberToObject(root, "kp", p.kp);
    cJSON_AddNumberToObject(root, "ki", p.ki);
    cJSON_AddNumberToObject(root, "kd", p.kd);
    cJSON_AddNumberToObject(root, "deadzone", p.deadzone);
    cJSON_AddNumberToObject(root, "max_rate_dps", p.max_rate_dps);
    cJSON_AddNumberToObject(root, "max_step_deg", p.max_step_deg);
    cJSON_AddNumberToObject(root, "limit_pan_deg", p.limit_pan_deg);
    cJSON_AddNumberToObject(root, "limit_tilt_deg", p.limit_tilt_deg);
    cJSON_AddNumberToObject(root, "lost_frames", p.lost_frames);
    cJSON_AddNumberToObject(root, "preview_fps", p.preview_fps);
    cJSON_AddBoolToObject(root, "tilt_enabled", p.tilt_enabled);
    cJSON_AddBoolToObject(root, "mirror", p.mirror);
    cJSON_AddNumberToObject(root, "config_version", face_follow_logic::kConfigVersion);
    char* text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    std::string out = text != nullptr ? text : "{\"ok\":false}";
    if (text != nullptr) cJSON_free(text);
    return out;
}

// ============================================================================
// 网络任务
// ============================================================================
void FaceFollow::TaskEntry(void* arg) {
    static_cast<FaceFollow*>(arg)->RunLoop();
}

void FaceFollow::RunLoop() {
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        ESP_LOGE(TAG, "socket() failed: errno=%d", errno);
        running_.store(false);
        task_handle_ = nullptr;
        vTaskDelete(nullptr);
        return;
    }
    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(face_follow_logic::kPort);
    if (bind(listen_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(listen_fd, 2) != 0) {
        ESP_LOGE(TAG, "bind/listen %d failed: errno=%d", face_follow_logic::kPort, errno);
        close(listen_fd);
        running_.store(false);
        task_handle_ = nullptr;
        vTaskDelete(nullptr);
        return;
    }
    listen_fd_ = listen_fd;
    ESP_LOGI(TAG, "listening on :%d", face_follow_logic::kPort);

    while (running_.load(std::memory_order_acquire)) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(listen_fd, &rfds);
        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 200 * 1000;   // 200ms 轮询，保证 Stop 及时响应
        const int s = select(listen_fd + 1, &rfds, nullptr, nullptr, &tv);
        if (s <= 0) continue;
        if (!FD_ISSET(listen_fd, &rfds)) continue;

        sockaddr_in peer{};
        socklen_t plen = sizeof(peer);
        const int cfd = accept(listen_fd, reinterpret_cast<sockaddr*>(&peer), &plen);
        if (cfd < 0) continue;
        client_fd_ = cfd;
        client_count_total_.fetch_add(1);
        client_connected_.store(true, std::memory_order_release);
        ESP_LOGI(TAG, "PC client connected");
        pid_.Reset();
        missed_.store(0);
        last_ctrl_us_ = 0;
        // 每个客户端重新以当前角度为原点，避免客户端切换后基准漂移
        StepperMotor::GetInstance().GetAngles(origin_h_, origin_v_);
        HandleClient(cfd);
        has_face_.store(false);
        client_connected_.store(false);
        client_fd_ = -1;
        close(cfd);
        ESP_LOGI(TAG, "PC client disconnected");
    }
    close(listen_fd);
    listen_fd_ = -1;
    task_handle_ = nullptr;
    vTaskDelete(nullptr);
}

bool FaceFollow::SendAll(int fd, const void* data, size_t len) {
    const char* p = static_cast<const char*>(data);
    size_t sent = 0;
    while (sent < len) {
        const int n = send(fd, p + sent, len - sent, 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool FaceFollow::SendJsonLine(int fd, const char* json) {
    std::string out(json);
    out += '\n';
    return SendAll(fd, out.data(), out.size());
}

void FaceFollow::HandleClient(int fd) {
    // 发送超时，防止 PC 不读数据时阻塞任务
    timeval snd_tv{};
    snd_tv.tv_sec = 2;
    snd_tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &snd_tv, sizeof(snd_tv));

    char hello[192];
    snprintf(hello, sizeof(hello),
             "{\"type\":\"hello\",\"proto\":%d,\"device\":\"MOSS-550W\",\"port\":%d,"
             "\"fps\":%d,\"limit_pan\":120,\"limit_tilt\":90}",
             face_follow_logic::kProtocolVersion, face_follow_logic::kPort,
             GetParams().preview_fps);
    if (!SendJsonLine(fd, hello)) return;

    std::string linebuf;
    linebuf.reserve(256);
    int64_t last_frame_us = 0;
    int64_t last_face_rx_us = esp_timer_get_time();

    while (running_.load(std::memory_order_acquire)) {
        const auto params = GetParams();
        const int64_t frame_interval_us =
            1000000LL / (params.preview_fps > 0 ? params.preview_fps : 5);
        const int64_t now_us = esp_timer_get_time();
        int64_t wait_us = last_frame_us + frame_interval_us - now_us;
        if (wait_us < 0) wait_us = 0;
        if (wait_us > 200000) wait_us = 200000;

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        timeval tv{};
        tv.tv_sec = static_cast<long>(wait_us / 1000000);
        tv.tv_usec = static_cast<long>(wait_us % 1000000);
        const int s = select(fd + 1, &rfds, nullptr, nullptr, &tv);
        if (!running_.load(std::memory_order_acquire)) break;
        if (s > 0 && FD_ISSET(fd, &rfds)) {
            char buf[512];
            const int n = recv(fd, buf, sizeof(buf), 0);
            if (n <= 0) break;   // 对端断开
            linebuf.append(buf, static_cast<size_t>(n));
            // 防止异常客户端无限发送不换行数据占满内存
            if (linebuf.size() > 2048) linebuf.clear();
            size_t pos = 0;
            while ((pos = linebuf.find('\n')) != std::string::npos) {
                std::string line = linebuf.substr(0, pos);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                linebuf.erase(0, pos + 1);
                if (!line.empty()) {
                    HandleControlLine(line);
                    last_face_rx_us = esp_timer_get_time();
                }
            }
        }

        // 预览回传：按当前 preview_fps 发 JPEG 帧
        const int64_t t = esp_timer_get_time();
        if (t - last_frame_us >= frame_interval_us) {
            last_frame_us = t;
            if (camera_ != nullptr) {
                std::string jpeg;
                if (camera_->GetJpegFrame(jpeg) && !jpeg.empty()) {
                    char hdr[96];
                    snprintf(hdr, sizeof(hdr), "{\"type\":\"frame\",\"len\":%u}",
                             static_cast<unsigned>(jpeg.size()));
                    if (!SendJsonLine(fd, hdr)) break;
                    if (!SendAll(fd, jpeg.data(), jpeg.size())) break;
                    if (!SendAll(fd, "\n", 1)) break;
                }
            }
        }

        // 长时间没有任何坐标/心跳（>1.5s）：视为丢脸，避免 PC 异常退出后云台继续追旧坐标
        if (has_face_.load(std::memory_order_acquire) &&
            t - last_face_rx_us > 1500000LL) {
            has_face_.store(false);
            pid_.Reset();
            missed_.store(GetParams().lost_frames);
            ESP_LOGW(TAG, "no face data for 1.5s, follow paused");
        }
    }
    // 断开时停止继续跟随（当前一次移动会自然按平滑曲线走完）
    has_face_.store(false);
    pid_.Reset();
}

// ============================================================================
// 协议解析与控制
// ============================================================================
void FaceFollow::HandleControlLine(const std::string& line) {
    cJSON* root = cJSON_Parse(line.c_str());
    if (root == nullptr) return;   // 非 JSON 行直接忽略

    const cJSON* type = cJSON_GetObjectItemCaseSensitive(root, "type");
    const char* type_str = cJSON_IsString(type) ? type->valuestring : "";

    if (std::strcmp(type_str, "ping") == 0) {
        if (client_fd_ >= 0) SendJsonLine(client_fd_, "{\"type\":\"pong\"}");
        cJSON_Delete(root);
        return;
    }

    if (std::strcmp(type_str, "config") == 0) {
        auto p = GetParams();
        const cJSON* reset = cJSON_GetObjectItemCaseSensitive(root, "reset");
        if (cJSON_IsTrue(reset)) {
            p = face_follow_logic::Defaults();
        } else {
            auto get_num = [&](const char* key, float& dst, float scale) {
                const cJSON* it = cJSON_GetObjectItemCaseSensitive(root, key);
                if (cJSON_IsNumber(it)) dst = static_cast<float>(it->valuedouble) / scale;
            };
            // 整型字段（丢脸帧数 / 预览帧率）单独取值，避免把 int 绑定到 float&
            auto get_int = [&](const char* key, int& dst) {
                const cJSON* it = cJSON_GetObjectItemCaseSensitive(root, key);
                if (cJSON_IsNumber(it)) dst = it->valueint;
            };
            get_num("kp_x100", p.kp, 100.0f);
            get_num("ki_x100", p.ki, 100.0f);
            get_num("kd_x100", p.kd, 100.0f);
            get_num("deadzone_x1000", p.deadzone, 1000.0f);
            get_num("max_rate_dps", p.max_rate_dps, 1.0f);
            get_num("max_step_deg", p.max_step_deg, 1.0f);
            get_num("limit_pan_deg", p.limit_pan_deg, 1.0f);
            get_num("limit_tilt_deg", p.limit_tilt_deg, 1.0f);
            get_int("lost_frames", p.lost_frames);
            get_int("preview_fps", p.preview_fps);
            const cJSON* tilt = cJSON_GetObjectItemCaseSensitive(root, "tilt");
            if (cJSON_IsBool(tilt) || cJSON_IsNumber(tilt)) {
                p.tilt_enabled = cJSON_IsBool(tilt) ? cJSON_IsTrue(tilt) : (tilt->valueint != 0);
            }
            const cJSON* mirror = cJSON_GetObjectItemCaseSensitive(root, "mirror");
            if (cJSON_IsBool(mirror) || cJSON_IsNumber(mirror)) {
                p.mirror = cJSON_IsBool(mirror) ? cJSON_IsTrue(mirror) : (mirror->valueint != 0);
            }
        }
        SetParams(p);
        if (client_fd_ >= 0) {
            SendJsonLine(client_fd_, "{\"type\":\"ack\",\"ok\":true,\"saved\":true}");
        }
        cJSON_Delete(root);
        return;
    }

    // 坐标 / 有效性帧：{x,y} 或 {valid:false}
    const cJSON* valid_item = cJSON_GetObjectItemCaseSensitive(root, "valid");
    const cJSON* x_item = cJSON_GetObjectItemCaseSensitive(root, "x");
    const cJSON* y_item = cJSON_GetObjectItemCaseSensitive(root, "y");
    const bool explicitly_invalid = cJSON_IsBool(valid_item) && !cJSON_IsTrue(valid_item);
    if (explicitly_invalid || (!cJSON_IsNumber(x_item) && !cJSON_IsNumber(y_item))) {
        if (explicitly_invalid) HandleMissed();
        cJSON_Delete(root);
        return;
    }
    if (!cJSON_IsNumber(x_item) || !cJSON_IsNumber(y_item)) {
        cJSON_Delete(root);
        return;
    }
    const float x = face_follow_logic::ClampFloat(static_cast<float>(x_item->valuedouble), 0.0f, 1.0f);
    const float y = face_follow_logic::ClampFloat(static_cast<float>(y_item->valuedouble), 0.0f, 1.0f);
    cJSON_Delete(root);

    // 有效坐标：清零丢脸计数并做一次闭环控制
    missed_.store(0);
    has_face_.store(true, std::memory_order_release);
    face_x_.store(x, std::memory_order_release);
    face_y_.store(y, std::memory_order_release);

    const int64_t now_us = esp_timer_get_time();
    float dt = 0.1f;
    if (last_ctrl_us_ > 0) {
        dt = static_cast<float>(now_us - last_ctrl_us_) / 1000000.0f;
    }
    last_ctrl_us_ = now_us;
    if (dt < 0.02f) dt = 0.02f;
    if (dt > 0.50f) dt = 0.50f;

    const auto p = GetParams();
    auto& motor = StepperMotor::GetInstance();
    float h_abs = 0.0f, v_abs = 0.0f;
    motor.GetAngles(h_abs, v_abs);
    if (!origin_valid_) {
        origin_h_ = h_abs;
        origin_v_ = v_abs;
        origin_valid_ = true;
    }

    pid_.SetGains(p.kp, p.ki, p.kd);
    pid_.SetDeadzone(p.deadzone);
    pid_.SetAxisSign(TRACK_PAN_SIGN, TRACK_TILT_SIGN);
    // 单帧最小步进 0.05° 让细分指令也能动起来；由平滑启停与对准阈值兜底防抖
    pid_.SetLimits(p.max_rate_dps, p.max_step_deg, 0.05f,
                   p.limit_pan_deg, p.limit_tilt_deg);

    PidInput in;
    in.cur_h_deg = h_abs - origin_h_;
    in.cur_v_deg = v_abs - origin_v_;
    in.dt = dt;
    in.tilt_enabled = p.tilt_enabled;

    TrackResult target{};
    target.valid = true;
    target.track_id = 1;
    target.cx = x;
    target.cy = y;
    const PidOutput out = pid_.Compute(target, in);

    angle_h_.store(in.cur_h_deg);
    angle_v_.store(in.cur_v_deg);
    err_h_.store(out.err_h_deg);
    err_v_.store(out.err_v_deg);

    // 闭环驱动：电机空闲才下发，忙则等下一帧按最新实际角度收敛
    if (out.move && !motor.IsBusy()) {
        motor.RotateToAngles(origin_h_ + out.h_target_deg,
                             origin_v_ + out.v_target_deg);
    }
}

void FaceFollow::HandleMissed() {
    const int m = missed_.fetch_add(1, std::memory_order_acq_rel) + 1;
    const auto p = GetParams();
    if (face_follow_logic::IsTargetLost(m, p.lost_frames)) {
        if (has_face_.exchange(false, std::memory_order_acq_rel)) {
            // 丢脸达到阈值：复位控制器并停止下发新的转动目标。
            // 正在执行的最后一段移动会按平滑减速曲线自然走完（缓慢停止），
            // 不会急停丢步，也不会继续追旧坐标。
            pid_.Reset();
            ESP_LOGI(TAG, "face lost %d frames -> follow paused", m);
        }
    }
}
