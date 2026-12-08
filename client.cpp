#include "console.h"
#include <condition_variable>

using namespace std;

mutex finish_mutex;
condition_variable finished;
atomic<bool> receiver_done{false};

//死循环收服务器的广播消息并打印
void receive_loop(SOCKET connection) {
    string message;
    uint64_t last_sequence = 0;
    for (;;) {
        const auto result = receive_message(connection, message, &running);
        if (result != ReceiveResult::ok) {
            // 该线程已停止
            if (!running) break;
            output(result == ReceiveResult::closed ? "Server closed the connection." : "Connection interrupted or invalid frame.");
            break;
        }
        // 和server规定了 6 位传输 ：broadcast_locked
        const auto part = fields(message);
        if (part.size() == 6 && part[0] == "EVENT") {
            uint64_t number = 0;
            try { number = stoull(part[1]); }
            catch (...) { output("Invalid event sequence."); break; }
            // 序列号
            if (last_sequence && number != last_sequence + 1) output("[notice] Event sequence is not consecutive.");
            last_sequence = number;
            // 输出
            if (part[3] == "CHAT") output("(#" + part[1] + " | " + part[2] + ") <" + part[4] + "> " + part[5]);
            else output("(#" + part[1] + " | " + part[2] + ") [System] " + part[4] + " " + part[5]);
        } 
        else if (part.size() == 3 && (part[0] == "ERROR" || part[0] == "BYE")) {
            output("(" + part[1] + ") [" + part[0] + "] " + part[2]);
            if (part[0] == "BYE") break;
        } 
        else { output("Unexpected server message."); break; }
    }
    // receive 线程收到之后改变锁并且通知主线程结束
    running = false;
    // 
    {
        lock_guard<mutex> lock(finish_mutex);//自动锁，为了更改receiver_done
        receiver_done = true;
    }
    finished.notify_all();
}

int main() {
    if (!start_network()) return 1;
    init_console();
    const auto args = arguments();
    if (args.size() > 4) { output("Usage: client.exe [nickname] [server IPv4] [port]"); WSACleanup(); return 1; }
    string nickname;
    if (args.size() > 1) nickname = args[1];
    else { output("Please input your nickname (<= 48 UTF-8 bytes):"); if (!read_line(nickname)) { WSACleanup(); return 0; } }
    if (!valid_text(nickname, MAX_NAME_BYTES) || nickname.find_first_not_of(' ') == string::npos) {
        output("Invalid nickname."); WSACleanup(); return 1;
    }
    const string server_ip = args.size() > 2 ? args[2] : "127.0.0.1";
    unsigned short port = SERVER_PORT;
    if (args.size() > 3 && !parse_port(args[3], port)) { output("Invalid port."); WSACleanup(); return 1; }
    // 1. 创建客户端自己的 Socket。
    SOCKET connection = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (connection == INVALID_SOCKET) { print_socket_error("socket"); WSACleanup(); return 1; }
    // 2. 指定服务器的地址。客户端自己的端口交给 Windows 分配。
    sockaddr_in server{};
    server.sin_family = AF_INET;
    server.sin_port = htons(port);
    if (inet_pton(AF_INET, server_ip.c_str(), &server.sin_addr) != 1) {
        output("Invalid server IPv4 address."); closesocket(connection); WSACleanup(); return 1;
    }
    if (connect(connection, reinterpret_cast<sockaddr*>(&server), sizeof(server)) == SOCKET_ERROR) {
        print_socket_error("connect"); closesocket(connection); WSACleanup(); return 1;
    }
    DWORD timeout = 10000;
    if (setsockopt(connection, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout)) == SOCKET_ERROR
        || setsockopt(connection, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout)) == SOCKET_ERROR) {
        print_socket_error("setsockopt"); closesocket(connection); WSACleanup(); return 1;
    }
    sockaddr_in local{};
    int local_size = sizeof(local);
    if (getsockname(connection, reinterpret_cast<sockaddr*>(&local), &local_size) == 0)
        output("[Info] Bound to local port: " + to_string(ntohs(local.sin_port)));
    // 先完成应用层 HELLO/WELCOME，再启动接收线程。
    string reply;
    //连接上立刻发 hello
    if (!send_message(connection, "HELLO\t" + nickname)
        || receive_message(connection, reply) != ReceiveResult::ok) {
        output("Handshake failed."); closesocket(connection); WSACleanup(); return 1;
    }
    const auto welcome = fields(reply);
    if (welcome.size() != 4 || welcome[0] != "WELCOME") {
        output("Server rejected login: " + reply); closesocket(connection); WSACleanup(); return 1;
    }
    timeout = 0; // 接收线程通过 select 每 200ms 检查退出，不在 recv 超时后重用连接。
    if (setsockopt(connection, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout)) == SOCKET_ERROR) {
        print_socket_error("setsockopt"); closesocket(connection); WSACleanup(); return 1;
    }
    output("=== Joined room at " + server_ip + ':' + to_string(port) + " as <" + nickname + "> (id=" + welcome[1] + ") ===");
    output("Type message and press Enter to send. Commands: /help, /quit");
    // 3. 主线程只处理输入/发送，接收线程随时显示群聊消息。
    // 分出两个线程—thread（函数，该函数对应的参数）
    thread receiver(receive_loop, connection);
    string text;
    while (running && read_line(text)) {
        if (text == "/quit") break;
        if (text == "/help") { output("Usage: enter text to broadcast to all online users; /quit to leave."); continue; }
        if (!valid_text(text, MAX_CHAT_BYTES)) { output("Invalid input: must be 1..4096 UTF-8 bytes without control characters."); continue; }
        if (!send_message(connection, "CHAT\t" + text)) { output("Send failed."); break; }
    }
    // 4. 请求退出，最多等 5 秒 BYE；shutdown 唤醒 recv，join 后才关闭 Socket。
    if (!receiver_done) {
        send_message(connection, "QUIT");
        unique_lock<mutex> lock(finish_mutex);
        finished.wait_for(lock, chrono::seconds(5), [] { return receiver_done.load(); });
    }
    running = false;
    shutdown(connection, SD_BOTH);
    receiver.join();
    closesocket(connection);
    WSACleanup();
    output("=== Disconnected from server ===");
    return 0;
}
