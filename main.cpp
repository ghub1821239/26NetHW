#define _WIN32_WINNT 0x0601
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <pcap.h>
#include <cstring>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>
#include "ethernet.h"

namespace {
volatile LONG stopRequested = 0;

BOOL WINAPI consoleHandler(DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) return FALSE;
    InterlockedExchange(&stopRequested, 1);
    return TRUE;
}

bool readNumber(const std::string& text, int limit, int& value) {
    std::istringstream input(text);
    std::string extra;
    return (input >> value) && !(input >> extra) && value > 0 && value <= limit;
}

// 预设过滤条件，避免演示时输入复杂的 BPF 表达式。
bool validFilter(const std::string& filter) {
    return filter == "all" || filter == "ip" || filter == "arp" ||
           filter == "ip6" || filter == "icmp" || filter == "tcp" || filter == "udp";
}

bool setCaptureFilter(pcap_t* handle, const std::string& filter) {
    if (filter == "all") return true;
    bpf_program program{};
    if (pcap_compile(handle, &program, filter.c_str(), 1, PCAP_NETMASK_UNKNOWN) != 0) {
        std::cerr << "编译过滤条件失败：" << pcap_geterr(handle) << '\n';
        return false;
    }
    const int result = pcap_setfilter(handle, &program);
    pcap_freecode(&program);
    if (result != 0) std::cerr << "设置过滤条件失败：" << pcap_geterr(handle) << '\n';
    return result == 0;
}

void printDevices(const std::vector<pcap_if_t*>& devices) {
    std::cout << "\n可捕获设备（编号以本次列表为准）：\n";
    for (std::size_t i = 0; i < devices.size(); ++i) {
        const pcap_if_t* device = devices[i];
        std::cout << i + 1 << ". "
                  << (device->description ? device->description : "未提供描述");
        if (device->flags & PCAP_IF_LOOPBACK) std::cout << " [回环设备]";
        std::cout << "\n   " << device->name;
        for (pcap_addr_t* a = device->addresses; a; a = a->next) {
            if (!a->addr || a->addr->sa_family != AF_INET) continue;
            const auto* addr = reinterpret_cast<const sockaddr_in*>(a->addr);
            const auto* bytes = reinterpret_cast<const unsigned char*>(&addr->sin_addr);
            std::cout << "  IPv4=" << static_cast<int>(bytes[0]) << '.'
                      << static_cast<int>(bytes[1]) << '.'
                      << static_cast<int>(bytes[2]) << '.' << static_cast<int>(bytes[3]);
        }
        std::cout << '\n';
    }
}

void printPacket(unsigned int number, const pcap_pkthdr& header,
                 const unsigned char* data, unsigned int& shortFrames) {
    EthernetFields fields;
    if (!parseEthernet(data, header.caplen, fields)) {
        ++shortFrames;
        std::cout << number << "  [不足 14 字节，无法解析以太网首部] caplen="
                  << header.caplen << '\n';
        return;
    }
    std::cout << std::left << std::setw(5) << number
              << std::setw(20) << fields.source
              << std::setw(20) << fields.destination
              << std::setw(9) << hexValue(fields.type, 4)
              << std::setw(9) << (fields.hasFirstByte ? hexValue(fields.firstByte, 2) : "N/A")
              << std::setw(14) << typeName(fields.type)
              << header.caplen << '/' << header.len << '\n';
}
// 捕获数据包，count=捕获上限帧数，seconds=最长秒数
int capturePackets(pcap_t* handle, int count, int seconds) {
    char error[PCAP_ERRBUF_SIZE]{};
    // 保证空闲网卡也能按时结束。
    if (pcap_setnonblock(handle, 1, error) != 0) {
        std::cerr << "设置非阻塞捕获失败：" << error << '\n';
        return 1;
    }
    // ctrl+C 能够退出
    if (!SetConsoleCtrlHandler(consoleHandler, TRUE)) {
        std::cerr << "注册 Ctrl+C 处理函数失败。\n";
        return 1;
    }
    std::cout << "\n捕获上限 " << count << " 帧，最长 " << seconds
              << " 秒；按 Ctrl+C 提前结束。\n"
              << "源MAC=Source MAC；目的MAC=Destination MAC；Type=类型/长度字段；\n"
              << "First=字段后第一个字节（偏移14）；Bytes=捕获长度/原始长度。\n\n"
              << std::left << std::setw(5) << "No."
              << std::setw(20) << "Source MAC" << std::setw(20) << "Destination MAC"
              << std::setw(9) << "Type" << std::setw(9) << "First"
              << std::setw(14) << "Protocol" << "Bytes\n"
              << std::string(90, '-') << '\n';
    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(seconds) * 1000;
    unsigned int received = 0, shortFrames = 0;
    int exitCode = 0;
    while (received < static_cast<unsigned int>(count) && GetTickCount64() < deadline &&
           InterlockedCompareExchange(&stopRequested, 0, 0) == 0) {
        pcap_pkthdr* header = nullptr;
        const unsigned char* data = nullptr;
        const int result = pcap_next_ex(handle, &header, &data);
        if (result == 0) { Sleep(10); continue; }
        if (result == PCAP_ERROR_BREAK) break;
        if (result < 0) {
            std::cerr << "捕获失败：" << pcap_geterr(handle) << '\n';
            exitCode = 1;
            break;
        }
        printPacket(++received, *header, data, shortFrames);
    }
    SetConsoleCtrlHandler(consoleHandler, FALSE);
    std::cout << "\n捕获结束：共 " << received << " 帧，其中首部不足 14 字节 "
              << shortFrames << " 帧。未保存原始数据包。\n";
    if (!received) std::cout << "未捕获到数据，可检查网卡选择或产生正常网络通信后重试。\n";
    return exitCode;
}
} // namespace

int main(int argc, char* argv[]) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    if (argc == 2 && std::string(argv[1]) == "--help") {
        std::cout << "用法：main.exe [网卡编号 [帧数 [秒数 [过滤条件]]]]\n"
                  << "      main.exe --list\n"
                  << "不带参数时交互选择网卡；默认 20 帧、30 秒，先达到的条件结束。\n"
                  << "帧数范围 1~1000000，秒数范围 1~3600；帧数仅计算通过过滤条件的帧。\n"
                  << "过滤条件：all（默认不过滤）、ip（IPv4）、arp、ip6（IPv6）、icmp（IPv4）、tcp、udp。\n"
                  << "示例：make run ARGS=\"4 8 30 icmp\"\n";
        return 0;
    }
    const bool listOnly = argc == 2 && std::string(argv[1]) == "--list";
    int choice = 0, count = 20, seconds = 30;
    const std::string filter = argc == 5 ? argv[4] : "all";
    if (argc > 5 || (!listOnly && argc >= 2 && !readNumber(argv[1], 1000000, choice)) ||
        (argc >= 3 && !readNumber(argv[2], 1000000, count)) ||
        (argc >= 4 && !readNumber(argv[3], 3600, seconds)) || !validFilter(filter)) {
        std::cerr << "参数无效。请执行 main.exe --help 查看用法。\n";
        return 1;
    }
    if (!std::strstr(pcap_lib_version(), "Npcap")) {
        std::cerr << "当前加载的不是 Npcap，请安装 Npcap 并配置其 DLL 搜索路径。\n";
        return 1;
    }
    char error[PCAP_ERRBUF_SIZE]{};
    pcap_if_t* rawDevices = nullptr;
    if (pcap_findalldevs(&rawDevices, error) == -1) {
        std::cerr << "获取设备列表失败：" << error << '\n';
        return 1;
    }
    std::unique_ptr<pcap_if_t, decltype(&pcap_freealldevs)> owner(rawDevices, pcap_freealldevs);
    std::vector<pcap_if_t*> devices;
    for (auto* device = rawDevices; device; device = device->next) devices.push_back(device);
    if (devices.empty()) {
        std::cerr << "未找到捕获设备，请检查 Npcap 驱动及运行权限。\n";
        return 1;
    }
    printDevices(devices);
    if (listOnly) return 0;
    if (argc == 1) {
        std::string line;
        while (true) {
            std::cout << "\n选择以太网或普通 WLAN 网卡编号（q 退出）：";
            if (!std::getline(std::cin, line) || line == "q") return 0;
            if (readNumber(line, static_cast<int>(devices.size()), choice)) break;
            std::cout << "编号无效，请重新输入。\n";
        }
    }
    if (choice > static_cast<int>(devices.size())) {
        std::cerr << "网卡编号超出本次设备列表范围。\n";
        return 1;
    }
    const std::string deviceName = devices[choice - 1]->name;
    std::cout << "\n打开设备：" << deviceName << '\n';
    // snaplen=65536，promisc=0（非混杂模式），读取缓冲超时=100 ms。
    std::unique_ptr<pcap_t, decltype(&pcap_close)> handle(
        pcap_open_live(deviceName.c_str(), 65536, 0, 100, error), pcap_close);
    owner.reset(); // 已复制设备名，设备列表不再使用。
    if (!handle) {
        std::cerr << "打开网卡失败：" << error << "\n请检查 Npcap 驱动或以管理员身份运行。\n";
        return 1;
    }
    const int linkType = pcap_datalink(handle.get());
    if (linkType != DLT_EN10MB) {
        std::cerr << "所选设备不提供以太网帧（链路类型=" << linkType
                  << "），不能按 MAC 首部解析。请选择以太网或普通 WLAN 网卡。\n";
        return 1;
    }
    if (!setCaptureFilter(handle.get(), filter)) return 1;
    std::cout << "过滤条件：" << filter
              << (filter == "all" ? "（不过滤）\n" : "（仅计数并显示匹配的帧）\n");
    // 本程序只捕获；演示 ICMP 时，在另一终端运行 ping 产生通信。
    return capturePackets(handle.get(), count, seconds);
}
