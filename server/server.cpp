/**
 * server.cpp — Book Management Server (Windows)
 *
 * 架构:
 *   1. 启动时通过 ConnectionPool 连接池初始化数据库连接
 *   2. ThreadPool 线程池复用工作线程处理客户端连接
 *   3. 每个工作线程通过 getConnection() 从池中借连接，用完自动归还
 *
 * 编译 (MSVC):
 *   cl /EHsc /std:c++17 /I"D:\ConnectionPool" server.cpp task.cpp ^
 *      D:\ConnectionPool\ConnectionPool.cpp ^
 *      /link mysqlcppconn.lib ws2_32.lib
 *
 * 或者 g++ (MinGW):
 *   g++ -std=c++17 -I"D:/ConnectionPool" -o server.exe ^
 *       server.cpp task.cpp D:/ConnectionPool/ConnectionPool.cpp ^
 *       -lmysqlcppconn -lws2_32 -lpthread
 *
 * 运行:
 *   server.exe [port] [config_file]
 *   默认: server.exe 8888 D:\ConnectionPool\db_config.conf
 */

#include <iostream>
#include <string>
#include <vector>
#include <thread>
#include <mutex>
#include <sstream>
#include <cstring>
#include <cstdlib>
#include <cppconn/prepared_statement.h>
#include <cppconn/statement.h>

 // ── 引入 Windows Socket ──
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")

// ── 引入连接池 ──
#include "ConnectionPool.h"
#include "Config.h"

// ── 引入线程池 ──
#include "task.h"

using namespace std;

// ====================================================================
// 全局锁：保证多线程打印不交错
// ====================================================================
mutex g_cout_mutex;

// ====================================================================
// 从 socket 读取一行，以 \n 结尾
// 返回空字符串表示连接断开或出错
// ====================================================================
string readLine(SOCKET sock) {
    string line;
    char ch;
    while (true) {
        int n = recv(sock, &ch, 1, 0);
        if (n <= 0) return "";       // 连接关闭 / 出错
        if (ch == '\n') break;
        if (ch != '\r') line += ch;
    }
    return line;
}

// ====================================================================
// 向 socket 发送一行，自动追加 \n
// ====================================================================
bool sendLine(SOCKET sock, const string& line) {
    string data = line + "\n";
    size_t total = 0;
    while (total < data.size()) {
        int n = send(sock, data.c_str() + total,
            (int)(data.size() - total), 0);
        if (n <= 0) return false;
        total += n;
    }
    return true;
}

// ====================================================================
// 解析命令 "CMD|p1|p2|..."
// ====================================================================
vector<string> parseCmd(const string& cmd) {
    vector<string> parts;
    istringstream ss(cmd);
    string item;
    while (getline(ss, item, '|'))
        parts.push_back(item);
    return parts;
}

// ====================================================================
// 处理客户端 —— 线程池工作函数 (void* 参数)
// ====================================================================
void handleClient(void* arg) {
    // 从 void* 取出 socket，然后释放堆内存
    SOCKET client_sock = *(SOCKET*)arg;
    delete (SOCKET*)arg;

    auto tid = this_thread::get_id();

    {
        lock_guard<mutex> lk(g_cout_mutex);
        cout << "[+] 客户端已连接, thread=" << tid << endl;
    }

    try {
        while (true) {
            string raw = readLine(client_sock);
            if (raw.empty()) break;          // 客户端断开

            auto parts = parseCmd(raw);
            if (parts.empty()) continue;

            string op = parts[0];

            // ── VIEW_ALL（查看全部书籍） ──
            if (op == "VIEW_ALL") {
                ConnGuard conn = ConnectionPool::getInstance()->getConnection();
                if (!conn) {
                    sendLine(client_sock, "ERROR|Failed to get DB connection from pool");
                    continue;
                }

                sql::Statement* stmt = conn->createStatement();
                sql::ResultSet* res = stmt->executeQuery(
                    "SELECT book_id, title, author, published_date FROM books");

                vector<string> rows;
                while (res->next()) {
                    string row = to_string(res->getInt("book_id")) + "|" +
                        res->getString("title") + "|" +
                        res->getString("author") + "|" +
                        res->getString("published_date");
                    rows.push_back(row);
                }

                sendLine(client_sock, "OK|" + to_string(rows.size()));
                for (auto& r : rows)
                    sendLine(client_sock, r);
                sendLine(client_sock, "END");

                delete res;
                delete stmt;

                {
                    lock_guard<mutex> lk(g_cout_mutex);
                    cout << "[DB] VIEW_ALL -> " << rows.size()
                        << " rows  (thread " << tid
                        << ", 空闲=" << ConnectionPool::getInstance()->getIdleCount()
                        << "/活跃=" << ConnectionPool::getInstance()->getActiveCount()
                        << ")" << endl;
                }
            }

            // ── VIEW_ONE（按书籍编号查询单本） ──
            else if (op == "VIEW_ONE" && parts.size() >= 2) {
                ConnGuard conn = ConnectionPool::getInstance()->getConnection();
                if (!conn) {
                    sendLine(client_sock, "ERROR|Failed to get DB connection from pool");
                    continue;
                }

                sql::PreparedStatement* ps = conn->prepareStatement(
                    "SELECT book_id, title, author, published_date FROM books WHERE book_id=?");
                ps->setInt(1, stoi(parts[1]));
                sql::ResultSet* res = ps->executeQuery();

                if (res->next()) {
                    string row = to_string(res->getInt("book_id")) + "|" +
                        res->getString("title") + "|" +
                        res->getString("author") + "|" +
                        res->getString("published_date");

                    sendLine(client_sock, "OK|1");
                    sendLine(client_sock, row);
                    sendLine(client_sock, "END");

                    {
                        lock_guard<mutex> lk(g_cout_mutex);
                        cout << "[DB] VIEW_ONE book_id=" << parts[1]
                            << " -> found  (thread " << tid << ")" << endl;
                    }
                }
                else {
                    sendLine(client_sock, "ERROR|Book ID " + parts[1] + " not found");

                    {
                        lock_guard<mutex> lk(g_cout_mutex);
                        cout << "[DB] VIEW_ONE book_id=" << parts[1]
                            << " -> NOT found  (thread " << tid << ")" << endl;
                    }
                }

                delete res;
                delete ps;
            }

            // ── ADD（添加书籍） ──
            else if (op == "ADD" && parts.size() >= 4) {
                ConnGuard conn = ConnectionPool::getInstance()->getConnection();
                if (!conn) {
                    sendLine(client_sock, "ERROR|Failed to get DB connection from pool");
                    continue;
                }

                sql::PreparedStatement* ps = conn->prepareStatement(
                    "INSERT INTO books (title, author, published_date) "
                    "VALUES (?, ?, ?)");
                ps->setString(1, parts[1]);
                ps->setString(2, parts[2]);
                ps->setString(3, parts[3]);
                ps->execute();
                delete ps;

                sendLine(client_sock, "OK");

                lock_guard<mutex> lk(g_cout_mutex);
                cout << "[DB] ADD \"" << parts[1]
                    << "\"  (thread " << tid << ")" << endl;
            }

            // ── MODIFY（修改书籍） ──
            else if (op == "MODIFY" && parts.size() >= 5) {
                ConnGuard conn = ConnectionPool::getInstance()->getConnection();
                if (!conn) {
                    sendLine(client_sock, "ERROR|Failed to get DB connection from pool");
                    continue;
                }

                sql::PreparedStatement* ps = conn->prepareStatement(
                    "UPDATE books SET title=?, author=?, published_date=? "
                    "WHERE book_id=?");
                ps->setString(1, parts[2]);
                ps->setString(2, parts[3]);
                ps->setString(3, parts[4]);
                ps->setInt(4, stoi(parts[1]));
                int affected = ps->executeUpdate();
                delete ps;

                if (affected > 0) {
                    sendLine(client_sock, "OK");

                    lock_guard<mutex> lk(g_cout_mutex);
                    cout << "[DB] MODIFY book_id=" << parts[1]
                        << "  (thread " << tid << ")" << endl;
                }
                else {
                    sendLine(client_sock, "ERROR|Book ID " + parts[1] + " not found, nothing modified");

                    lock_guard<mutex> lk(g_cout_mutex);
                    cout << "[DB] MODIFY book_id=" << parts[1]
                        << " -> NOT found, nothing modified  (thread " << tid << ")" << endl;
                }
            }

            // ── DELETE（删除书籍） ──
            else if (op == "DELETE" && parts.size() >= 2) {
                ConnGuard conn = ConnectionPool::getInstance()->getConnection();
                if (!conn) {
                    sendLine(client_sock, "ERROR|Failed to get DB connection from pool");
                    continue;
                }

                sql::PreparedStatement* ps = conn->prepareStatement(
                    "DELETE FROM books WHERE book_id=?");
                ps->setInt(1, stoi(parts[1]));
                int affected = ps->executeUpdate();
                delete ps;

                if (affected > 0) {
                    sendLine(client_sock, "OK");

                    lock_guard<mutex> lk(g_cout_mutex);
                    cout << "[DB] DELETE book_id=" << parts[1]
                        << "  (thread " << tid << ")" << endl;
                }
                else {
                    sendLine(client_sock, "ERROR|Book ID " + parts[1] + " not found, nothing deleted");

                    lock_guard<mutex> lk(g_cout_mutex);
                    cout << "[DB] DELETE book_id=" << parts[1]
                        << " -> NOT found, nothing deleted  (thread " << tid << ")" << endl;
                }
            }

            // ── 未知命令 ──
            else {
                sendLine(client_sock,
                    "ERROR|Unknown command or missing parameters");
            }
        }

    }
    catch (sql::SQLException& e) {
        lock_guard<mutex> lk(g_cout_mutex);
        cerr << "[!] MySQL 异常 (thread " << tid << "): "
            << e.what() << endl;
        sendLine(client_sock,
            string("ERROR|Database: ") + e.what());
    }
    catch (exception& e) {
        lock_guard<mutex> lk(g_cout_mutex);
        cerr << "[!] 异常 (thread " << tid << "): "
            << e.what() << endl;
    }

    closesocket(client_sock);

    {
        lock_guard<mutex> lk(g_cout_mutex);
        cout << "[-] 客户端断开, thread=" << tid << endl;
    }
}

// ====================================================================
// 主函数
// ====================================================================
int main(int argc, char* argv[]) {
    int    listen_port = 8888;
    string config_file = "D:\\ConnectionPool\\db_config.conf";

    if (argc > 1) listen_port = atoi(argv[1]);
    if (argc > 2) config_file = argv[2];

    // ── 步骤 1. 初始化连接池 ──
    cout << "========================================" << endl;
    cout << "  Book Management Server (Windows)" << endl;
    cout << "========================================" << endl;
    cout << "[Pool] 正在初始化数据库连接池..." << endl;

    ConnectionPool* pool = ConnectionPool::getInstance();
    if (!pool->initFromConfig(config_file)) {
        cerr << "[Pool] 连接池初始化失败，请检查配置文件: " << config_file << endl;
        system("pause");
        return 1;
    }

    cout << "[Pool] 连接池就绪  (空闲=" << pool->getIdleCount()
        << ", 活跃=" << pool->getActiveCount() << ")" << endl;

    // ── 步骤 2. 创建线程池 ──
    // min=4: 最少保持 4 个工作线程待命
    // max=16: 忙时最多扩展到 16 个工作线程
    ThreadPool threadPool(4, 16);
    cout << "[ThreadPool] 线程池就绪  (min=4, max=16)" << endl;

    // ── 步骤 3. 初始化 Winsock ──
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        cerr << "WSAStartup 失败" << endl;
        system("pause");
        return 1;
    }

    // ── 步骤 4. 创建监听 socket ──
    SOCKET srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv == INVALID_SOCKET) {
        cerr << "创建 socket 失败: " << WSAGetLastError() << endl;
        WSACleanup();
        system("pause");
        return 1;
    }

    int opt = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR,
        (const char*)&opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons((u_short)listen_port);

    if (::bind(srv, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
        cerr << "端口 " << listen_port << " 绑定失败: " << WSAGetLastError() << endl;
        closesocket(srv);
        WSACleanup();
        system("pause");
        return 1;
    }

    if (listen(srv, SOMAXCONN) == SOCKET_ERROR) {
        cerr << "listen 失败: " << WSAGetLastError() << endl;
        closesocket(srv);
        WSACleanup();
        system("pause");
        return 1;
    }

    cout << "[Net]  监听端口: " << listen_port << endl;
    cout << "[Net]  等待客户端连接..." << endl;
    cout << "========================================" << endl;

    // ── 步骤 5. 主循环：接受连接 → 投递到线程池 ──
    while (true) {
        sockaddr_in cli_addr{};
        int         cli_len = sizeof(cli_addr);
        SOCKET      cli = accept(srv, (sockaddr*)&cli_addr, &cli_len);

        if (cli == INVALID_SOCKET) {
            cerr << "accept 失败: " << WSAGetLastError() << endl;
            continue;
        }

        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &cli_addr.sin_addr, ip, sizeof(ip));

        {
            lock_guard<mutex> lk(g_cout_mutex);
            cout << "[*] 新连接来自 " << ip
                << "  (池活跃=" << threadPool.getAliveNum()
                << ", 忙=" << threadPool.getBusyNum() << ")" << endl;
        }

        // 将 socket 包装成 Task，投递给线程池
        // （socket 在堆上分配，handleClient 中释放）
        SOCKET* pCli = new SOCKET(cli);
        threadPool.addTask(Task(handleClient, pCli));
    }

    closesocket(srv);
    WSACleanup();
    return 0;
}
