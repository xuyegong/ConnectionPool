#ifndef __CONNECTION_POOL_H__
#define __CONNECTION_POOL_H__

#include <mysql_driver.h>
#include <mysql_connection.h>
#include <cppconn/statement.h>
#include <cppconn/exception.h>
#include <queue>
#include <mutex>
#include <thread>
#include <condition_variable>
#include <memory>
#include <string>
#include <iostream>
#include <chrono>


// 前向声明
class ConnectionPool;

// ========== 自定义删除器（Deleter）==========
// 当 unique_ptr 析构时，不会 delete 连接，而是把连接归还给连接池
class ConnectionDeleter {
public:
    ConnectionDeleter();
    ConnectionDeleter(ConnectionPool* p);
    void operator()(sql::Connection* conn);
private:
    ConnectionPool* pool;
};

// 连接句柄类型别名：业务层拿到的就是这个
// 离开作用域时自动调用 ConnectionDeleter::operator()，归还连接到池中
typedef std::unique_ptr<sql::Connection, ConnectionDeleter> ConnGuard;

// ========== 连接池主类 ==========
class ConnectionPool {
    // 让 Deleter 能访问 returnConnection
    friend class ConnectionDeleter;

public:
    // 单例：获取连接池实例（C++11 Magic Static，线程安全）
    static ConnectionPool* getInstance();

    // 初始化连接池（方式1：直接传参，必须在使用前调用一次）
    void init(const std::string& host, const std::string& user,
        const std::string& password, const std::string& schema,
        int minSize, int maxSize);

    // 初始化连接池（方式2：从配置文件读取参数）
    // 配置文件格式: key=value，支持 # 注释
    // 需要的 key: host, user, password, schema, min_size, max_size
    bool initFromConfig(const std::string& configFile);

    // 获取一个连接（返回智能指针，用完自动归还）
    ConnGuard getConnection();

    // 获取连接池状态
    int getActiveCount();   // 总连接数（队列中的 + 正在使用的）
    int getIdleCount();     // 空闲连接数（在队列中等着被取走）

    // 析构：优雅关闭连接池
    ~ConnectionPool();

private:
    // 私有构造（单例模式）
    ConnectionPool();
    ConnectionPool(const ConnectionPool&) = delete;
    ConnectionPool& operator=(const ConnectionPool&) = delete;

    // 归还连接到队列中（由 Deleter 调用）
    void returnConnection(sql::Connection* conn);

    // 创建一条新的数据库连接
    sql::Connection* createConnection();

    // 销毁一条连接
    void destroyConnection(sql::Connection* conn);

    // 检测连接是否存活（SELECT 1）
    bool isConnectionAlive(sql::Connection* conn);

    // 管理者线程函数（静态方法，用 void* 传 this）
    static void* managerFunc(void* arg);

    // ========== 数据库连接信息 ==========
    std::string host;
    std::string user;
    std::string password;
    std::string schema;

    // ========== 连接队列 ==========
    std::queue<sql::Connection*> connectionQueue;

    // ========== 线程同步 ==========
    std::mutex poolMutex;                        // 连接池锁
    std::condition_variable_any notEmptyCond;    // 队列非空条件变量

    // ========== 管理者线程 ==========
    std::thread* managerThread;

    // ========== 连接池配置 ==========
    int minSize;      // 最小连接数
    int maxSize;      // 最大连接数
    int activeCount;  // 当前存活的连接总数
    int idleCount;    // 当前空闲连接数（队列中的）

    // ========== 状态标志 ==========
    bool shutdown;     // 是否正在关闭池
    bool initialized;  // 是否已初始化

    // ========== 常量 ==========
    static const int EXPAND_COUNT = 2;  // 每次扩容创建的连接数
};

#endif

