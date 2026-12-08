#include "console.h"
#include <algorithm>
#include <memory>

using namespace std;

// 普通记录结构，不是 Socket 封装类；实际收发仍调用原生 send/recv。
struct Client {
    SOCKET socket = INVALID_SOCKET;
    unsigned id = 0;
    string name;
    bool joined = false;                   // 由 clients_mutex 保护。
    //防止两个线程同时给同一个人发消息导致交错
    mutex send_mutex;                 
    atomic<bool> done{false};
};
//名单 clients 数组
mutex clients_mutex;
//广播顺序与 ++sequence
mutex event_mutex;     

struct Worker { shared_ptr<Client> client; thread task; };
vector<shared_ptr<Client>> clients;               
uint64_t sequence = 0;
atomic<bool> network_running{true};    // 先发送 BYE，再让接收线程结束。

bool send_to(const shared_ptr<Client>& client, const string& message) {
    lock_guard<mutex> lock(client->send_mutex);
    if (client->socket == INVALID_SOCKET) return false;
    if (send_message(client->socket, message)) return true;
    // 发送失败就唤醒该连接的接收线程，关闭
    shutdown(client->socket, SD_BOTH);       
    return false;
}

vector<shared_ptr<Client>> snapshot(bool joined_only) {
    // 锁住全局名单防止变化
    lock_guard<mutex> lock(clients_mutex);
    vector<shared_ptr<Client>> result;
    for (auto& client : clients) if (!joined_only || client->joined) result.push_back(client);
    return result;
}

// 调用者持有 event_mutex；从列表取快照后，释放列表锁再执行网络发送。
void broadcast_locked(const string& kind, const string& name, const string& text) {
    const auto seq = ++sequence;
    const auto now = timestamp();
    const auto event = "EVENT\t" + to_string(seq) + '\t' + now
                     + '\t' + kind + '\t' + name + '\t' + text;
    for (auto& client : snapshot(true)) send_to(client, event);
    output("[Broadcast #" + to_string(seq) + " | " + now + " | " + kind + "] <" + name + "> " + text);
}

void serve_client(const shared_ptr<Client>& client) {
    const SOCKET peer = client->socket;      // 当前线程拥有接收与最终关闭的责任。
    string message;
    bool joined = false;
    // 检查连接是否顺利
    if (receive_message(peer, message, &network_running, GetTickCount64() + 10000) == ReceiveResult::ok) {
        const auto hello = fields(message);
        lock_guard<mutex> order(event_mutex);
        if (running && hello.size() == 2 && hello[0] == "HELLO"
            && valid_text(hello[1], MAX_NAME_BYTES)
            && hello[1].find_first_not_of(' ') != string::npos) {
            bool duplicate = false;
            {
                lock_guard<mutex> lock(clients_mutex);
                for (auto& other : clients) if (other->joined && other->name == hello[1]) duplicate = true;
            }
            if (!duplicate && send_to(client, "WELCOME\t" + to_string(client->id)
                                      + '\t' + hello[1] + '\t' + timestamp())) {
                {
                    lock_guard<mutex> lock(clients_mutex);
                    client->name = hello[1];
                    client->joined = joined = true;
                }
                broadcast_locked("JOIN", client->name, "joined the room");
            } else if (duplicate) {
                send_to(client, "ERROR\t" + timestamp() + "\tNickname already in use");
            }
        } else {
            send_to(client, "ERROR\t" + timestamp() + "\tFirst message must be HELLO with a valid nickname");
        }
    }
    // 聊天时可长时间空闲，但每 200ms 检查退出标志。
    // 循环收聊天消息
    while (joined && network_running) {
        const auto result = receive_message(peer, message, &network_running);
        if (result != ReceiveResult::ok) break;
        if (!network_running) break;
        const auto parts = fields(message);
        if (parts.size() == 1 && parts[0] == "QUIT") {
            send_to(client, "BYE\t" + timestamp() + "\tGoodbye");
            break;
        }
        if (parts.size() != 2 || parts[0] != "CHAT" || !valid_text(parts[1], MAX_CHAT_BYTES)) {
            send_to(client, "ERROR\t" + timestamp() + "\tExpected CHAT and 1..4096 bytes of UTF-8 text, or QUIT");
            continue;
        }
        lock_guard<mutex> order(event_mutex);
        if (running) broadcast_locked("CHAT", client->name, parts[1]);
    }
    // quit 之后一个一个的 erase
    {
        lock_guard<mutex> order(event_mutex);
        bool was_joined = false;
        {
            lock_guard<mutex> lock(clients_mutex);
            was_joined = client->joined;
            client->joined = false;
            // 而是从 clients 数组里找到当前对应的 quit 删掉
            clients.erase(remove(clients.begin(), clients.end(), client), clients.end());
        }
        // 广播
        if (was_joined && running) broadcast_locked("LEAVE", client->name, "left the room");
    }
    // 发给
    {
        // 不让发送+关闭
        lock_guard<mutex> lock(client->send_mutex);
        shutdown(peer, SD_BOTH);
        closesocket(peer);
        client->socket = INVALID_SOCKET;
    }
    client->done = true;
}

void accept_clients(SOCKET listener, vector<Worker>& workers) {
    unsigned next_id = 1;
    while (running) {
        // 回收已结束线程，避免大量连接/退出后不断累积线程资源。
        for (auto it = workers.begin(); it != workers.end();) {
            if (it->client->done) { it->task.join(); it = workers.erase(it); }
            else ++it;
        }
        fd_set ready;
        FD_ZERO(&ready);
        FD_SET(listener, &ready);
        timeval timeout{0, 200000};          // 最多等 200ms，随后检查退出标志。
        const int count = select(0, &ready, nullptr, nullptr, &timeout);
        if (count == SOCKET_ERROR) { running = false; break; }
        if (count == 0 || !running) continue;
        sockaddr_in remote{};
        int remote_size = sizeof(remote);
        SOCKET peer = accept(listener, reinterpret_cast<sockaddr*>(&remote), &remote_size);
        if (peer == INVALID_SOCKET) { if (running) print_socket_error("accept"); continue; }
        DWORD send_timeout = 3000, receive_timeout = 0;
        if (setsockopt(peer, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&send_timeout), sizeof(send_timeout))
              == SOCKET_ERROR
            || setsockopt(peer, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&receive_timeout), sizeof(receive_timeout))
              == SOCKET_ERROR) {
            closesocket(peer);
            continue;
        }
        auto client = make_shared<Client>();
        client->socket = peer;
        client->id = next_id++;
        bool full = false;
        {
            lock_guard<mutex> lock(clients_mutex);
            full = clients.size() >= MAX_CLIENTS;
            if (!full) clients.push_back(client);
        }
        if (full) {
            send_message(peer, "ERROR\t" + timestamp() + "\tRoom is full (32 connections)");
            closesocket(peer);
            continue;
        }
        char ip[INET_ADDRSTRLEN]{};
        inet_ntop(AF_INET, &remote.sin_addr, ip, sizeof(ip));
        output("[+] Client(id=" + to_string(client->id) + ") connected from " + ip + ':' + to_string(ntohs(remote.sin_port)));
        workers.push_back({client, thread(serve_client, client)});
    }
}

int main() {
    if (!start_network()) return 1;
    init_console();
    const auto args = arguments();
    const string bind_ip = args.size() > 1 ? args[1] : "127.0.0.1";
    unsigned short port = SERVER_PORT;
    if (args.size() > 3 || (args.size() > 2 && !parse_port(args[2], port))) {
        output("Usage: server.exe [bind IPv4] [port]"); WSACleanup(); return 1;
    }
    // 1. 创建用于等待连接的 Socket。AF_INET=IPv4，SOCK_STREAM=流式(必须先连接上)，对应TCP，SOCK_DGRAM是无连接的 UDP。
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == INVALID_SOCKET) { print_socket_error("socket"); WSACleanup(); return 1; }
    BOOL exclusive = TRUE;
    if (setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                   reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) == SOCKET_ERROR) {
        print_socket_error("setsockopt"); closesocket(listener); WSACleanup(); return 1;
    }
    // 2. 绑定本机地址与端口。默认仍练习本机通信，传入 0.0.0.0 可监听局域网接口。
    sockaddr_in address{};// struct
    // CPU默认小端　网络默认大端
    // 补充：本实验的 Windows x86/x64 主机是小端；CPU 并非全都使用小端。
    address.sin_family = AF_INET;// 只给server的OS看没必要转成大端
    address.sin_port = htons(port);// host to network short 转成大端 ntohs 转回小端
    // sin_addr 要求二进制，所以转换一下，把IP转换为二进制 presentation to network
    if (inet_pton(AF_INET, bind_ip.c_str(), &address.sin_addr) != 1) {
        output("Invalid bind IPv4 address."); closesocket(listener); WSACleanup(); return 1;
    }
    if (::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR
        || listen(listener, SOMAXCONN) == SOCKET_ERROR) {
        print_socket_error("bind/listen"); closesocket(listener); WSACleanup(); return 1;
    }
    output("=== Chat Server started at " + bind_ip + ':' + to_string(port) + " ===");
    output("Type /users to list online members, or /quit to stop the server.");
    vector<Worker> workers;
    thread accepter(accept_clients, listener, ref(workers));
    string command;
    while (running && read_line(command)) {
        if (command == "/quit") break;
        if (command == "/users") {
            const auto online = snapshot(true);
            output("Online users (" + to_string(online.size()) + "):");
            for (auto& client : online) output("  - [id=" + to_string(client->id) + "] " + client->name);
        } else if (!command.empty()) output("Unknown command. Available: /users, /quit");
    }
    running = false;
    accepter.join();                        // 停止 accept 后再关闭监听 Socket。
    closesocket(listener);
    {
        lock_guard<mutex> order(event_mutex);
        for (auto& client : snapshot(true)) send_to(client, "BYE\t" + timestamp() + "\tServer shutting down");
        network_running = false;
        for (auto& client : snapshot(false)) {
            lock_guard<mutex> lock(client->send_mutex);
            if (client->socket != INVALID_SOCKET) shutdown(client->socket, SD_BOTH);
        }
    }
    for (auto& worker : workers) worker.task.join();
    WSACleanup();
    output("=== Server shut down cleanly ===");
    return 0;
}
