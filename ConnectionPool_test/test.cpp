#include "ConnectionPool.h"
#include "Config.h"
#include <vector>
#include <ctime>
#include <iomanip>

// ============================================================
// 模拟业务：从连接池获取连接，执行 SQL，自动归还
// ============================================================
void doBusiness(int taskId) {
    ConnGuard conn = ConnectionPool::getInstance()->getConnection();

    if (conn == nullptr) {
        std::cerr << "task " << taskId << " getConnection failed!" << std::endl;
        return;
    }

    try {
        sql::Statement* stmt = conn->createStatement();
        sql::ResultSet* res = stmt->executeQuery(
            "SELECT book_id, title, author, published_date FROM books LIMIT 10");
        // 模拟真实业务：遍历结果集，读取每条数据
        int rowCount = 0;
        while (res->next()) {
            int id = res->getInt("book_id");
            std::string title = res->getString("title");
            rowCount++;
        }
        delete res;
        delete stmt;
    }
    catch (sql::SQLException& e) {
        std::cerr << "task " << taskId << " SQL error: " << e.what() << std::endl;
        return;
    }

    // conn 离开作用域自动归还，未设 sleep，不长期占用连接
}

// ============================================================
// 多线程业务：每个线程执行多次任务
// ============================================================
void threadFunc(int threadId, int taskCount) {
    for (int i = 0; i < taskCount; i++) {
        doBusiness(threadId * 1000 + i);
    }
}

// ============================================================
// 对照组：每次新建连接，不使用连接池
// ============================================================
void doBusinessWithoutPool(const std::string& host, const std::string& user,
    const std::string& password, const std::string& schema,
    int taskId) {
    sql::Connection* conn = nullptr;
    try {
        sql::mysql::MySQL_Driver* driver = sql::mysql::get_mysql_driver_instance();
        conn = driver->connect(host, user, password);
        conn->setSchema(schema);

        sql::Statement* stmt = conn->createStatement();
        sql::ResultSet* res = stmt->executeQuery(
            "SELECT book_id, title, author, published_date FROM books LIMIT 10");
        // 模拟真实业务：遍历结果集
        int rowCount = 0;
        while (res->next()) {
            int id = res->getInt("book_id");
            std::string title = res->getString("title");
            rowCount++;
        }
        delete res;
        delete stmt;

        conn->close();
        delete conn;
    }
    catch (sql::SQLException& e) {
        std::cerr << "task " << taskId << " failed: " << e.what() << std::endl;
        if (conn) delete conn;
    }
}

void threadFuncWithoutPool(const std::string& host, const std::string& user,
    const std::string& password, const std::string& schema,
    int threadId, int taskCount) {
    for (int i = 0; i < taskCount; i++) {
        doBusinessWithoutPool(host, user, password, schema, threadId * 1000 + i);
    }
}

// ============================================================
// 主函数
// ============================================================
int main() {
    std::cout << std::fixed << std::setprecision(3);
    std::cout << "=========================================" << std::endl;
    std::cout << "   数据库连接池测试程序" << std::endl;
    std::cout << "=========================================" << std::endl;

    Config cfg;
    if (!cfg.load("db_config.conf")) {
        std::cerr << "无法读取配置文件 db_config.conf，程序退出" << std::endl;
        return 1;
    }
    std::string host = cfg.getString("host");
    std::string user = cfg.getString("user");
    std::string password = cfg.getString("password");
    std::string schema = cfg.getString("schema");

    // ===== 测试参数 =====
    const int THREAD_COUNT = 50;      // 并发线程数
    const int TASKS_PER_THREAD = 20;  // 每线程执行的任务数
    const int TOTAL_TASKS = THREAD_COUNT * TASKS_PER_THREAD;

    std::cout << "\n测试参数: " << THREAD_COUNT << " 线程 x "
        << TASKS_PER_THREAD << " 次/线程 = " << TOTAL_TASKS << " 次操作"
        << "（未设 sleep，不长期占用连接）" << std::endl;


    // ===== 测试1：连接池模式 =====
    std::cout << "\n===== 测试1：连接池模式 =====" << std::endl;

    ConnectionPool* pool = ConnectionPool::getInstance();
    if (!pool->initFromConfig("db_config.conf")) {
        std::cerr << "连接池初始化失败，请检查数据库连接是否正常" << std::endl;
        return 1;
    }

    clock_t start = clock();
    std::thread* threads = new std::thread[THREAD_COUNT];
    for (int i = 0; i < THREAD_COUNT; i++) {
        threads[i] = std::thread(threadFunc, i, TASKS_PER_THREAD);
    }
    for (int i = 0; i < THREAD_COUNT; i++) {
        threads[i].join();
    }
    delete[] threads;
    clock_t end = clock();
    double poolTime = (double)(end - start) / CLOCKS_PER_SEC;

    std::cout << "\n连接池模式耗时: " << poolTime << " 秒" << std::endl;
    std::cout << "池状态: 活跃=" << pool->getActiveCount()
        << ", 空闲=" << pool->getIdleCount() << std::endl;

    // ===== 测试2：无连接池模式（对比） =====
    std::cout << "\n===== 测试2：无连接池模式（每次新建连接） =====" << std::endl;

    start = clock();
    threads = new std::thread[THREAD_COUNT];
    for (int i = 0; i < THREAD_COUNT; i++) {
        threads[i] = std::thread(threadFuncWithoutPool,
            host, user, password, schema, i, TASKS_PER_THREAD);
    }
    for (int i = 0; i < THREAD_COUNT; i++) {
        threads[i].join();
    }
    delete[] threads;
    end = clock();
    double noPoolTime = (double)(end - start) / CLOCKS_PER_SEC;

    std::cout << "\n无连接池模式耗时: " << noPoolTime << " 秒" << std::endl;

    // ===== 性能对比 =====
    double speedup = (poolTime > 0) ? (noPoolTime / poolTime) : 0;
    double timeSaved = noPoolTime - poolTime;

    std::cout << "\n=========================================" << std::endl;
    std::cout << "    性能对比：控制变量法" << std::endl;
    std::cout << "=========================================" << std::endl;
    std::cout << "总操作数         : " << TOTAL_TASKS << " 次" << std::endl;
    std::cout << "并发线程数       : " << THREAD_COUNT << "（全部同时）" << std::endl;
    std::cout << "SQL 语句         : SELECT * FROM books LIMIT 10（含数据读取）" << std::endl;
    std::cout << "连接池模式       : " << poolTime << " 秒" << std::endl;
    std::cout << "无连接池模式     : " << noPoolTime << " 秒" << std::endl;
    std::cout << "节省时间         : " << timeSaved << " 秒" << std::endl;
    if (speedup > 1.0) {
        std::cout << "加速比           : " << speedup << " x" << std::endl;
    }
    std::cout << std::endl;
    // ── QPS（吞吐率）指标 ──
    double poolQPS = (poolTime > 0) ? (TOTAL_TASKS / poolTime) : 0;
    double noPoolQPS = (noPoolTime > 0) ? (TOTAL_TASKS / noPoolTime) : 0;
    double qpsImprove = (noPoolQPS > 0) ? ((poolQPS - noPoolQPS) / noPoolQPS * 100) : 0;
    std::cout << "--- 吞吐率指标 (QPS) ---" << std::endl;
    std::cout << "连接池模式 QPS  : " << poolQPS << " ops/s" << std::endl;
    std::cout << "无连接池模式 QPS: " << noPoolQPS << " ops/s" << std::endl;
    std::cout << "QPS 提升         : " << qpsImprove << "%" << std::endl;

    std::cout << "\n原因：无连接池每次都要 TCP 三次握手 + MySQL 认证；" << std::endl;
    std::cout << "      连接池复用已有连接，只需从队列取空闲连接即可。" << std::endl;

    std::cout << "\n程序退出，连接池将自动析构并释放资源。" << std::endl;
    return 0;
}
