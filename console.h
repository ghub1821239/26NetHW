#pragma once
#include "protocol.h"
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <shellapi.h>

using namespace std;

// 只管理界面与输入，不封装 Socket。轮询输入使远端关闭时也能自动退出。
inline mutex screen_mutex;
inline wstring editing;
inline bool input_prompt = false;
inline bool input_console = false;
inline bool output_console = false;
inline bool virtual_terminal = false;
inline atomic<bool> running{true};

inline BOOL WINAPI console_control(DWORD event) {
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT) {
        running = false;
        return TRUE;
    }
    return FALSE;
}

inline void init_console() {
    DWORD mode = 0;
    input_console = GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) != 0;
    output_console = GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) != 0;
    if (output_console) {
        virtual_terminal = SetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE),
                                          mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
    }
    SetConsoleCtrlHandler(console_control, TRUE);
}

inline void write_console(const wstring& text) {
    DWORD written = 0;
    WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), text.data(),
                  static_cast<DWORD>(text.size()), &written, nullptr);
}

inline void output(const string& text) {
    lock_guard<mutex> lock(screen_mutex);
    if (output_console) {
        if (input_prompt) write_console(virtual_terminal ? L"\r\x1b[2K" : L"\r\n");
        write_console(wide(text) + L"\r\n");
        if (input_prompt) write_console(L"输入 > " + editing);
    } else {
        cout << text << endl;
    }
}

// Windows 命令行原生为 UTF-16；直接解析宽字符命令行，避免中文昵称被 argv 损坏。
inline vector<string> arguments() {
    int count = 0;
    LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count);
    vector<string> result;
    if (args) {
        for (int i = 0; i < count; ++i) result.push_back(utf8(args[i]));
        LocalFree(args);
    }
    return result;
}

// 不用 cin 死阻塞
// 支持UTF8
inline bool read_line(string& line) {
    line.clear();
    if (!input_console) {
        // 同时支持自动测试的管道输入和文件重定向。管道无数据时不阻塞退出。
        HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
        while (running) {
            if (GetFileType(input) == FILE_TYPE_PIPE) {
                DWORD available = 0;
                if (!PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr)) return false;
                if (!available) {
                    this_thread::sleep_for(chrono::milliseconds(25));
                    continue;
                }
            }
            char c = 0;
            DWORD count = 0;
            if (!ReadFile(input, &c, 1, &count, nullptr) || count == 0) return !line.empty();
            if (c == '\n') return true;
            if (c != '\r') line += c;
            if (line.size() > MAX_MESSAGE_BYTES) return true;
        }
        return false;
    }
    {
        lock_guard<mutex> lock(screen_mutex);
        editing.clear();
        input_prompt = true;
        if (output_console) write_console(L"输入 > ");
    }
    bool complete = false;
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    while (running) {
        // 直接读 Unicode 输入事件，避免 _kbhit 的窄字符探测和 _getwch 混用。
        // 输入法提交的汉字、粘贴文本都从 UnicodeChar 读取，不经过 ANSI 代码页。
        const DWORD ready = WaitForSingleObject(input, 25);
        if (ready == WAIT_TIMEOUT) continue;
        if (ready != WAIT_OBJECT_0) break;
        INPUT_RECORD record{};
        DWORD count = 0;
        if (!ReadConsoleInputW(input, &record, 1, &count)) break;
        if (!count || record.EventType != KEY_EVENT) continue;
        const auto& key = record.Event.KeyEvent;
        const wchar_t c = key.uChar.UnicodeChar;
        // Alt+数字输入在 Alt 松开时可能提交字符；普通松键不重复处理。
        if (!key.bKeyDown && !(key.wVirtualKeyCode == VK_MENU && c != 0)) continue;
        if (c == 0) continue; // 方向键、输入法尚未提交的组合键等不产生正文。
        lock_guard<mutex> lock(screen_mutex);
        if (c == L'\r') {
            line = utf8(editing);
            complete = true;
            break;
        }
        if (c == 3) { running = false; break; }
        for (WORD repeat = 0; repeat < key.wRepeatCount; ++repeat) {
            if (c == L'\b' && !editing.empty()) {
                editing.pop_back();
                if (!editing.empty() && editing.back() >= 0xd800 && editing.back() <= 0xdbff) editing.pop_back();
                if (output_console) {
                    if (virtual_terminal) write_console(L"\r\x1b[2K输入 > " + editing);
                    else write_console(L"\b \b");
                }
            } else if (c >= 32 && editing.size() < MAX_CHAT_BYTES) {
                editing += c;
                if (output_console) write_console(wstring(1, c));
            }
        }
    }
    lock_guard<mutex> lock(screen_mutex);
    input_prompt = false;
    editing.clear();
    if (output_console) write_console(L"\r\n");
    return complete;
}
