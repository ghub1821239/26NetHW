#ifndef LAB2_ETHERNET_H
#define LAB2_ETHERNET_H

#include <cstddef>
#include <iomanip>
#include <sstream>
#include <string>

// Npcap 提供的以太网数据从目的 MAC 开始，不包含前导码和 SFD。
struct EthernetFields {
    std::string source, destination;//MAC
    unsigned int type = 0;
    unsigned int firstByte = 0;
    bool hasFirstByte = false;
};

inline std::string hexValue(unsigned int value, int width) {
    std::ostringstream out;
    out << "0x" << std::uppercase << std::hex << std::setfill('0')
        << std::setw(width) << value;
    return out.str();
}

// 两位十六进制 MAC 输出格式。
inline std::string formatMac(const unsigned char* mac) {
    std::ostringstream out;
    for (int i = 0; i < 6; ++i)
        out << (i ? "-" : "") << std::uppercase << std::hex
            << std::setw(2) << std::setfill('0') << static_cast<unsigned int>(mac[i]);
    return out.str();
}
// npcap拿到的包之后拆分字段
inline bool parseEthernet(const unsigned char* data, std::size_t caplen,EthernetFields& fields) 
{
    fields = EthernetFields{};
    if (!data || caplen < 14) return false;
    fields.destination = formatMac(data);
    fields.source = formatMac(data + 6);
    // 按网络字节序组合，避免结构体对齐和未对齐访问问题。
    fields.type = (static_cast<unsigned int>(data[12]) << 8) | data[13];
    fields.hasFirstByte = caplen >= 15;
    if (fields.hasFirstByte) fields.firstByte = data[14];
    return true;
}

inline const char* typeName(unsigned int type) {
    switch (type) {
        case 0x0800: return "IPv4";
        case 0x0806: return "ARP";
        case 0x86DD: return "IPv6";
        case 0x8100: return "802.1Q";
        case 0x88A8: return "802.1ad";
        default: return type <= 1500 ? "802.3 length" :
                        type < 1536 ? "Undefined" : "Other";
    }
}

#endif
