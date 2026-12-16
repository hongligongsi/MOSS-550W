// ============================================================================
// 文件：net_lan.h
// 模块：局域网来源判定（纯逻辑，可主机单测）
// 职责：判断 IPv4 文本是否属于 RFC1918 私有网段或回环地址。
// 依据：10.0.0.0/8、172.16.0.0/12、192.168.0.0/16、127.0.0.0/8。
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

// 是否为私有/回环 IPv4（可信局域网来源）
inline bool IsPrivateIpv4Text(const std::string& ip) {
    int o[4] = {0, 0, 0, 0};
    if (!ParseIpv4(ip, o)) return false;
    if (o[0] == 10) return true;
    if (o[0] == 127) return true;
    if (o[0] == 192 && o[1] == 168) return true;
    if (o[0] == 172 && o[1] >= 16 && o[1] <= 31) return true;
    return false;
}

}  // namespace net_lan

#endif // ESP_550W_NET_LAN_H
