#pragma once
// GetTickCount64 会使用
#define _WIN32_WINNT 0x0601
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <cstdint>
#include <iostream>
#include <string>
#include <atomic>
using namespace std;

enum class ReceiveResult { ok, closed, error };

// 协议：[4 字节正文长度（网络字节序）][UTF-8 正文，不带字符串结尾的 \0]
// TCP 不保留消息边界
constexpr unsigned short SERVER_PORT = 55000;
constexpr uint32_t MAX_MESSAGE_BYTES = 65536;

inline bool start_network() 
{
    //console io 都设为 UTF8
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);
    // 请求 winsock 2.2
    WSADATA data{};
    const int error = WSAStartup(MAKEWORD(2, 2), &data);
    if (error != 0) {
        cerr << "网络初始化失败，错误码：" << error << '\n';
        return false;
    }
    return true;
}

inline void print_socket_error(const char* operation) 
{
    cerr << operation << "调用失败，错误码：" << WSAGetLastError() << '\n';
}

// send 成功也可能只发送部分数据：循环直到所有字节都交给系统。
inline bool send_all(SOCKET peer, const char* data, int length) {
    // 按照协议去传输
    int sent = 0;
    while (sent < length) {
        // 往 peer 发
        const int count = send(peer, data + sent, length - sent, 0);
        if (count == SOCKET_ERROR || count == 0) return false;
        sent += count;
    }
    return true;
}

// recv 返回 0 表示对方正常结束发送；中途结束说明当前消息不完整。
inline ReceiveResult receive_exact(SOCKET peer, char* data, int length,const atomic<bool>* keep_running = nullptr,ULONGLONG deadline = 0) 
{
    int received = 0;
    while (received < length) 
    {
        if ((keep_running && !keep_running->load()) || (deadline && GetTickCount64() >= deadline))
            return ReceiveResult::error;
        //一直不发 HELLO，select 每次只等 200 毫秒 反复 50 次
        if (keep_running) {
            // 在 recv 前等待可读；超时只检查退出，不影响已读取的半帧。
            // peer 放入集合
            fd_set readable;
            FD_ZERO(&readable);
            FD_SET(peer, &readable);
            timeval wait{0, 200000};
            const int ready = select(0, &readable, nullptr, nullptr, &wait);
            if (ready == 0) continue;
            if (ready == SOCKET_ERROR) return ReceiveResult::error;
        }
        // recv内部有一个FIFO的queue，里面存放着对方发过来的数据，recv会从这个queue里取数据出来，如果queue里没有数据了，就会阻塞等待对方发数据过来。
        // 因为处理速度不同步需要queue，长度就是给的len（本次最多读取的字节数）
        // FIN/阻塞等待
        const int count = recv(peer, data + received, length - received, 0);
        if (count == 0) {
            return received == 0 ? ReceiveResult::closed : ReceiveResult::error;
        }
        if (count == SOCKET_ERROR) return ReceiveResult::error;
        received += count;
    }
    return ReceiveResult::ok;
}

inline bool send_message(SOCKET peer, const string& text) {
    // 协议：[4 字节长度头][正文]
    // string size() 返回长度 data返回数据
    if (text.size() > MAX_MESSAGE_BYTES) return false;
    const auto length = htonl(static_cast<uint32_t>(text.size()));
    return send_all(peer, reinterpret_cast<const char*>(&length), sizeof(length))
        && send_all(peer, text.data(), static_cast<int>(text.size()));
}

inline ReceiveResult receive_message(SOCKET peer, string& text,const atomic<bool>* keep_running = nullptr,ULONGLONG deadline = 0) 
{
    uint32_t network_length = 0;
    // 先读出来长度
    const auto result = receive_exact(peer, reinterpret_cast<char*>(&network_length),sizeof(network_length), keep_running, deadline);
    if (result != ReceiveResult::ok) return result;
    const auto length = ntohl(network_length);
    if (length > MAX_MESSAGE_BYTES) return ReceiveResult::error;
    text.resize(length);
    if (length == 0) return ReceiveResult::ok;
    // 长度头已收到，这时正文没收完便断开也属于不完整消息。
    return receive_exact(peer, &text[0], static_cast<int>(length), keep_running, deadline) == ReceiveResult::ok
        ? ReceiveResult::ok : ReceiveResult::error;
}
