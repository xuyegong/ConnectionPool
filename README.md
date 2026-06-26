# Book Management - Server / Client

## 架构

```
  Ubuntu VM                              Windows
┌─────────────┐                    ┌─────────────────┐
│ Client Th 1 │__TCP__             │    Server        │
│ Client Th 2 │__TCP__             │  (thread/conn)   │
│   ...       │  ...               │       │          │
│ Client Th N │__TCP__             │  ConnectionPool  │──── MySQL
└─────────────┘                    │   (单例连接池)    │
                                   └─────────────────┘
```

- **Server** (Windows): 启动时初始化 ConnectionPool 连接池，每个客户端线程通过 `getConnection()` 借用一个连接，用完自动归还
- **Client** (Ubuntu): 多线程测试程序，每个线程独立 TCP 连接，发送命令，接收结果

## 连接池特性 (D:\ConnectionPool)

| 特性 | 说明 |
|------|------|
| 模式 | 单例 (Singleton) |
| 接口 | `ConnGuard getConnection()` — RAII 自动归还 |
| 扩缩容 | 管理线程每 5s 检查，自动扩容/缩容 |
| 心跳 | 空闲连接自动 SELECT 1 检测存活 |
| 配置 | 从 `db_config.conf` 读取 |

## 协议

文本行协议，`|` 分隔字段，`\n` 结尾：

| 命令 | 格式 | 响应 |
|------|------|------|
| 查询全部 | `VIEW_ALL` | `OK\|<行数>\n<数据行...>\nEND` |
| 添加 | `ADD\|title\|author\|date` | `OK` |
| 修改 | `MODIFY\|book_id\|title\|author\|date` | `OK` |
| 删除 | `DELETE\|book_id` | `OK` |
| 错误 | — | `ERROR\|<信息>` |

## 编译

### Server (Windows)

```bash
# Visual Studio 开发者命令行:
cl /EHsc /std:c++17 /I"." server.cpp ConnectionPool.cpp ^
   /link mysqlcppconn.lib ws2_32.lib

# 或 MinGW:
g++ -std=c++17 -I"." -o server.exe server.cpp ConnectionPool.cpp ^
    -lmysqlcppconn -lws2_32
```

### Client (Ubuntu)

```bash
cd book_server
make client
# 或: g++ -std=c++11 -pthread -o client client.cpp
```

## 运行

### 1. 确保 MySQL 运行且 testdb 库和 books 表已建立

```sql
CREATE DATABASE IF NOT EXISTS testdb;
USE testdb;
CREATE TABLE IF NOT EXISTS books (
    book_id INT AUTO_INCREMENT PRIMARY KEY,
    title VARCHAR(255),
    author VARCHAR(255),
    published_date DATE
);
```

### 2. 启动服务器 (Windows)

```bash
server.exe
# 或指定端口和配置文件:
server.exe 8888 D:\ConnectionPool\db_config.conf
```

### 3. 运行客户端 (Ubuntu)

```bash
# 10 个线程同时查询全部图书
./client 192.168.1.100 8888 10

# 5 个线程同时添加图书
./client 192.168.1.100 8888 5 "ADD|C++ Primer|Stanley|2025-01-01"
```

## 客户端输出示例

```
═══════════════════════════════════
  Book Client - 多线程测试
  服务器: 192.168.1.100:8888
  线程数: 10
  操作:   VIEW_ALL
═══════════════════════════════════
[Thread 1] ✓ 收到数据 OK  (5 条记录)
[Thread 3] ✓ 收到数据 OK  (5 条记录)
[Thread 2] ✓ 收到数据 OK  (5 条记录)
[Thread 5] ✓ 收到数据 OK  (5 条记录)
...
───────────────────────────────────
  完成: 成功 10 / 失败 0 / 总计 10
═══════════════════════════════════
```

## 项目文件

```
book_server/
├── server.cpp          ← Server (Windows), 使用 ConnectionPool
├── client.cpp          ← Client (Ubuntu), 纯 POSIX socket
├── ConnectionPool.h    ← 连接池头文件 (来自 D:\ConnectionPool)
├── ConnectionPool.cpp  ← 连接池实现
├── Config.h            ← 配置文件解析器
├── db_config.conf      ← 数据库连接配置
├── Makefile
└── README.md
```
