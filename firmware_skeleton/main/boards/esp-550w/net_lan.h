// ============================================================================
// 文件：net_lan.h
// 模块：局域网来源判定（纯逻辑，可主机单测）
// 职责：判断 IP 文本是否属于 RFC1918 私有网段 / 回环 / IPv6 私有地址。
// 依据：IPv4——10.0.0.0/8、172.16.0.0/12、192.168.0.0/16、127.0.0.0/8；
//       IPv6——::1、fe80::/10 链路本地、fc00::/7 唯一本地、::ffff:x.x.x.x 映射。
// 依赖：仅 C++ 标准库。
// ============================================================================
#ifndef ESP_550W_NET_LAN_H
#define ESP_550W_NET_LAN_H

#include <string>

namespace net_lan {

// 解析点分十进制 IPv4；成功返回 true
inline bool ParseIpv4(const std::string& ip, int octets[4]) {
    int idx = 0;
    int value = 0;
    bool any = false;
    for (size_t i = 0; i <= ip.size(); ++i) {
        if (i == ip.size() || ip[i] == '.') {
            if (!any || idx >= 4) return false;
            octets[idx++] = value;
            value = 0;
            any = false;
        } else if (ip[i] >= '0' && ip[i] <= '9') {
            any = true;
            value = value * 10 + (ip[i] - '0');
            if (value > 255) return false;
        } else {
            return false;
        }
    }
    return idx == 4;
}

// 是否为私有/回环 IPv4
inline bool IsPrivateIpv4Text(const std::string& ip) {
    int o[4] = {0, 0, 0, 0};
    if (!ParseIpv4(ip, o)) return false;
    if (o[0] == 10) return true;
    if (o[0] == 127) return true;
    if (o[0] == 192 && o[1] == 168) return true;
    if (o[0] == 172 && o[1] >= 16 && o[1] <= 31) return true;
    return false;
}

// 提取 IPv6 文本的首个 16 位段（十六进制）；失败返回 -1
// 处理 "::" 压缩开头（首段视为 0）与普通 "hextet:..." 形式
inline int FirstHextet(const std::string& ip) {
    if (ip.empty()) return -1;
    if (ip[0] == ':') {
        // "::" 压缩形式：首段为 0；单个 ":" 开头非法
        return (ip.size() > 1 && ip[1] == ':') ? 0 : -1;
    }
    int val = 0;
    bool any = false;
    for (size_t i = 0; i < ip.size() && ip[i] != ':'; ++i) {
        char c = ip[i];
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return -1;
        val = val * 16 + d;
        if (val > 0xFFFF) return -1;
        any = true;
    }
    return any ? val : -1;
}

// 是否为私有/回环 IP 文本（自动识别 IPv4 / IPv6）
// IPv6 白名单：::1 回环、fe80::/10 链路本地、fc00::/7 唯一本地、::ffff:x.x.x.x 映射
inline bool IsPrivateIpText(const std::string& ip) {
    if (ip.find(':') != std::string::npos) {
        // IPv6
        if (ip == "::1" || ip == "0:0:0:0:0:0:0:1") return true;
        // IPv4-mapped IPv6（::ffff:a.b.c.d）→ 按 IPv4 白名单判定
        // 只比前缀不区分大小写，手动小写化（保持纯标准库）
        if (ip.size() > 7) {
            std::string low;
            low.reserve(ip.size());
            for (char c : ip) {
                low += (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
            }
            const std::string pfx = "::ffff:";
            if (low.size() > pfx.size() && low.compare(0, pfx.size(), pfx) == 0) {
                return IsPrivateIpv4Text(low.substr(pfx.size()));
            }
        }
        int h = FirstHextet(ip);
        if (h < 0) return false;
        if (h >= 0xFE80 && h <= 0xFEBF) return true;   // fe80::/10 链路本地
        if ((h & 0xFE00) == 0xFC00) return true;        // fc00::/7 唯一本地
        return false;
    }
    return IsPrivateIpv4Text(ip);
}

}  // namespace net_lan

#endif // ESP_550W_NET_LAN_H
