// ============================================================================
// 文件：ota_logic.h
// 模块：本地 OTA 固件镜像校验（纯逻辑，不依赖 ESP-IDF，可做主机单元测试）
// 职责：解析 ESP32 应用镜像头与 esp_app_desc_t，校验魔数/工程名/版本与大小。
// 依据：ESP-IDF esp_image_header_t(24B) + esp_image_segment_header_t(8B) + esp_app_desc_t；
//       描述符魔数 0xABCD5432，版本字符串偏移 16，工程名偏移 48。
// 依赖：仅 C++ 标准库（C++17 即可编译）。
// 注意：解析只读前 288 字节，不校验段校验和与签名（那是 esp_ota_end 的职责）。
// ============================================================================
#ifndef ESP_550W_OTA_LOGIC_H
#define ESP_550W_OTA_LOGIC_H

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace ota_logic {

constexpr uint8_t kImageMagic = 0xE9;          // ESP 镜像头首字节
constexpr uint32_t kAppDescMagic = 0xABCD5432u; // esp_app_desc_t 魔数
constexpr size_t kAppDescOffset = 32;          // 24B 镜像头 + 8B 首段头
constexpr size_t kAppDescSize = 256;
constexpr size_t kMinImageSize = kAppDescOffset + kAppDescSize;

// 解析结果：valid 为 false 时其余字段不可用
struct ImageInfo {
    bool valid = false;
    std::string project_name;
    std::string version;
    std::string date;
    std::string time;
    std::string idf_version;
};

// 读取固定长度、以 '\0' 结尾的字段（未结尾时读满 max_len）
inline std::string ReadFixedString(const uint8_t* p, size_t max_len) {
    if (p == nullptr) return std::string();
    size_t n = 0;
    while (n < max_len && p[n] != 0) ++n;
    return std::string(reinterpret_cast<const char*>(p), n);
}

// 从镜像起始字节解析应用描述符
inline ImageInfo ParseImageHeader(const uint8_t* data, size_t len) {
    ImageInfo info;
    if (data == nullptr || len < kMinImageSize) return info;
    if (data[0] != kImageMagic) return info;

    const uint8_t* desc = data + kAppDescOffset;
    uint32_t magic = 0;
    std::memcpy(&magic, desc, sizeof(magic));
    if (magic != kAppDescMagic) return info;

    info.valid = true;
    info.version = ReadFixedString(desc + 16, 32);
    info.project_name = ReadFixedString(desc + 48, 32);
    info.time = ReadFixedString(desc + 80, 16);
    info.date = ReadFixedString(desc + 96, 16);
    info.idf_version = ReadFixedString(desc + 112, 32);
    return info;
}

// 解析形如 "3.0.1" 的版本号某段为数字；无数字返回 -1
inline int ParseVersionComponent(const std::string& s, size_t start, size_t* next) {
    size_t i = start;
    int v = 0;
    bool any = false;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
        any = true;
        if (v < 100000) v = v * 10 + (s[i] - '0');
        ++i;
    }
    if (next) *next = i;
    return any ? v : -1;
}

// 比较两个点分版本号：a<b 返回 -1，相等 0，a>b 返回 1
inline int CompareVersions(const std::string& a, const std::string& b) {
    size_t ia = 0, ib = 0;
    for (int seg = 0; seg < 4; ++seg) {
        size_t na = ia, nb = ib;
        int va = ParseVersionComponent(a, ia, &na);
        int vb = ParseVersionComponent(b, ib, &nb);
        if (va < 0 && vb < 0) return 0;
        if (va < 0) va = 0;
        if (vb < 0) vb = 0;
        if (va != vb) return va < vb ? -1 : 1;
        ia = (na < a.size() && a[na] == '.') ? na + 1 : a.size();
        ib = (nb < b.size() && b[nb] == '.') ? nb + 1 : b.size();
    }
    return 0;
}

// 大小校验：至少包含完整镜像头与应用描述符，且不超过目标分区容量
inline bool SizeFits(size_t content_len, size_t partition_size) {
    if (content_len < kMinImageSize) return false;
    if (partition_size > 0 && content_len > partition_size) return false;
    return true;
}

}  // namespace ota_logic

#endif // ESP_550W_OTA_LOGIC_H
