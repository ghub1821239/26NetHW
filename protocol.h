#pragma once
#include "transport.h"
#include <vector>
#include <sstream>
#include <iomanip>

using namespace std;

constexpr size_t MAX_NAME_BYTES = 48;
constexpr size_t MAX_CHAT_BYTES = 4096;
constexpr size_t MAX_CLIENTS = 32;

// 帧内字段用 TAB 分隔。正文禁止控制字符，因而不需要额外转义 TAB。
inline vector<string> fields(const string& message) {
    vector<string> result;
    size_t begin = 0;
    for (;;) {
        const auto end = message.find('\t', begin);
        result.push_back(message.substr(begin, end - begin));
        if (end == string::npos) return result;
        begin = end + 1;
    }
}

inline bool valid_text(const string& text, size_t maximum) {
    if (text.empty() || text.size() > maximum) return false;
    for (unsigned char c : text) if (c < 32 || c == 127) return false;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                              static_cast<int>(text.size()), nullptr, 0) > 0;
}

// 所有聊天时间统一取服务器 UTC，避免不同客户端时钟不一致。
inline string timestamp() {
    SYSTEMTIME time{};
    GetSystemTime(&time);
    ostringstream out;
    out << setfill('0') << setw(4) << time.wYear << '-'
        << setw(2) << time.wMonth << '-' << setw(2) << time.wDay << 'T'
        << setw(2) << time.wHour << ':' << setw(2) << time.wMinute << ':'
        << setw(2) << time.wSecond << '.' << setw(3) << time.wMilliseconds << 'Z';
    return out.str();
}

inline string utf8(const wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0, nullptr, nullptr);
    string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        &result[0], size, nullptr, nullptr);
    return result;
}

inline wstring wide(const string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    wstring result(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &result[0], size);
    return result;
}

inline bool parse_port(const string& text, unsigned short& port) {
    if (text.empty() || text.size() > 5) return false;
    unsigned value = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + static_cast<unsigned>(c - '0');
    }
    if (value == 0 || value > 65535) return false;
    port = static_cast<unsigned short>(value);
    return true;
}
