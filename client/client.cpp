/**
 * client.cpp — Book Management 多线程测试客户端 (Ubuntu/Linux)
 *
 * 用法:
 *   ./client <server_ip> <port> <thread_count> [operation]
 *
 * 示例:
 *   ./client 192.168.1.100 8888 10          # 10个线程同时 VIEW_ALL
 *   ./client 192.168.1.100 8888 1   VIEW_ONE|1
 *   ./client 192.168.1.100 8888 5  ADD|title|author|2025-01-01
 *   ./client 192.168.1.100 8888 1  MODIFY|1|new_title|new_author|2025-06-01
 *   ./client 192.168.1.100 8888 1  DELETE|3
 *
 * 编译 (Ubuntu):
 *   g++ -std=c++11 -pthread -o client client.cpp
 */

#include <iostream>
#include <string>
#include <vector>
#include <thread>
#include <mutex>
#include <sstream>
#include <cstring>
#include <cstdlib>
#include <atomic>

// ── POSIX socket ──
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <errno.h>

using namespace std;

// ──────────────────────────────────────
// 从 socket 读取一行
// ──────────────────────────────────────
string readLine(int sock) {
    string line;
    char ch;
    while (true) {
        ssize_t n = recv(sock, &ch, 1, 0);
        if (n <= 0) return "";
        if (ch == '\n') break;
        if (ch != '\r') line += ch;
    }
    return line;
}

// ──────────────────────────────────────
// 向 socket 发送一行
// ──────────────────────────────────────
bool sendLine(int sock, const string& line) {
    string data = line + "\n";
    size_t total = 0;
    while (total < data.size()) {
        ssize_t n = send(sock, data.c_str() + total,
                         data.size() - total, 0);
        if (n <= 0) return false;
        total += n;
    }
    return true;
}

// ──────────────────────────────────────
// 全局统计
// ──────────────────────────────────────
atomic<int> g_success{0};
atomic<int> g_fail{0};
mutex       g_print_mutex;

// ──────────────────────────────────────
// 单个客户端线程的工作函数
// ──────────────────────────────────────
void worker(int thread_id, const string& server_ip, int server_port,
            const string& command) {
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) {
        lock_guard<mutex> lk(g_print_mutex);
        cerr << "[Thread " << thread_id << "] 创建 socket 失败" << endl;
        g_fail++;
        return;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons((uint16_t)server_port);

    if (inet_pton(AF_INET, server_ip.c_str(), &addr.sin_addr) <= 0) {
        lock_guard<mutex> lk(g_print_mutex);
        cerr << "[Thread " << thread_id << "] IP 地址无效: "
             << server_ip << endl;
        close(sock);
        g_fail++;
        return;
    }

    // 连接服务器
    if (connect(sock, (sockaddr*)&addr, sizeof(addr)) < 0) {
        lock_guard<mutex> lk(g_print_mutex);
        cerr << "[Thread " << thread_id << "] 连接服务器失败" << endl;
        close(sock);
        g_fail++;
        return;
    }

    // 发送命令
    if (!sendLine(sock, command)) {
        lock_guard<mutex> lk(g_print_mutex);
        cerr << "[Thread " << thread_id << "] 发送命令失败" << endl;
        close(sock);
        g_fail++;
        return;
    }

    // 读取响应首行
    string firstLine = readLine(sock);
    if (firstLine.empty()) {
        lock_guard<mutex> lk(g_print_mutex);
        cerr << "[Thread " << thread_id << "] 服务器无响应" << endl;
        close(sock);
        g_fail++;
        return;
    }

    // 判断是否为 VIEW_ONE（需要打印数据内容）
    bool isViewOne = (command.rfind("VIEW_ONE", 0) == 0);

    // 检查是 OK 还是 ERROR
    if (firstLine.rfind("OK", 0) == 0) {
        // 判断是 "OK|<count>"（VIEW_ALL / VIEW_ONE）还是纯 "OK"（ADD/MODIFY/DELETE）
        size_t sep = firstLine.find('|');
        if (sep != string::npos) {
            // 有数据行，需要读到 END
            int rowCount = stoi(firstLine.substr(sep + 1));

            if (isViewOne) {
                // VIEW_ONE: 打印收到的实际数据
                while (true) {
                    string dataLine = readLine(sock);
                    if (dataLine.empty()) break;
                    if (dataLine == "END") break;
                    lock_guard<mutex> lk(g_print_mutex);
                    cout << "[Thread " << thread_id << "] 📖 " << dataLine << endl;
                }
            } else {
                // VIEW_ALL: 性能测试，只消费数据并统计条数
                while (true) {
                    string dataLine = readLine(sock);
                    if (dataLine.empty()) break;
                    if (dataLine == "END") break;
                }
                lock_guard<mutex> lk(g_print_mutex);
                cout << "[Thread " << thread_id << "] ✓ OK ("
                     << rowCount << " 条记录)" << endl;
            }
        } else {
            // ADD / MODIFY / DELETE: 只有 "OK"，无需等待更多数据
            lock_guard<mutex> lk(g_print_mutex);
            cout << "[Thread " << thread_id << "] ✓ OK" << endl;
        }
        g_success++;

    } else if (firstLine.rfind("ERROR", 0) == 0) {
        lock_guard<mutex> lk(g_print_mutex);
        cerr << "[Thread " << thread_id << "] ✗ 服务器返回错误: "
             << firstLine << endl;
        g_fail++;
    } else {
        lock_guard<mutex> lk(g_print_mutex);
        cerr << "[Thread " << thread_id << "] ✗ 未知响应: "
             << firstLine << endl;
        g_fail++;
    }

    close(sock);
}

// ──────────────────────────────────────
// 主函数
// ──────────────────────────────────────
int main(int argc, char* argv[]) {
    if (argc < 4) {
        cout << "用法: " << argv[0]
             << " <server_ip> <port> <thread_count> [operation]\n\n"
             << "示例:\n"
             << "  " << argv[0] << " 127.0.0.1 8888 10\n"
             << "  " << argv[0] << " 127.0.0.1 8888 1  VIEW_ONE|1\n"
             << "  " << argv[0] << " 127.0.0.1 8888 5 ADD|title|author|2025-01-01\n"
             << "  " << argv[0] << " 127.0.0.1 8888 1 MODIFY|1|new_title|new_author|2025-06-01\n"
             << "  " << argv[0] << " 127.0.0.1 8888 1 DELETE|3\n"
             << endl;
        return 1;
    }

    string server_ip = argv[1];
    int    port      = atoi(argv[2]);
    int    threads   = atoi(argv[3]);

    // 默认操作: VIEW_ALL
    string operation = "VIEW_ALL";
    if (argc > 4) operation = argv[4];

    cout << "═══════════════════════════════════" << endl;
    cout << "  Book Client - 多线程测试" << endl;
    cout << "  服务器: " << server_ip << ":" << port << endl;
    cout << "  线程数: " << threads << endl;
    cout << "  操作:   " << operation << endl;
    cout << "═══════════════════════════════════" << endl;

    // 创建线程
    vector<thread> ths;
    for (int i = 0; i < threads; i++) {
        ths.emplace_back(worker, i + 1, server_ip, port, operation);
    }

    // 等待所有线程结束
    for (auto& t : ths)
        t.join();

    cout << "───────────────────────────────────" << endl;
    cout << "  完成: 成功 " << g_success.load()
         << " / 失败 " << g_fail.load()
         << " / 总计 " << threads << endl;
    cout << "═══════════════════════════════════" << endl;

    return g_fail > 0 ? 1 : 0;
}
