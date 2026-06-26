#include "ConnectionPool.h"
#include "Config.h"

// ============================================================
// ConnectionDeleter 实现
// ============================================================

ConnectionDeleter::ConnectionDeleter() : pool(nullptr) {}

ConnectionDeleter::ConnectionDeleter(ConnectionPool* p) : pool(p) {}

// 核心：当 unique_ptr 析构时，不 delete 连接，而是归还到池中
void ConnectionDeleter::operator()(sql::Connection* conn) {
    if (conn == nullptr) {
        return;
    }
    if (pool != nullptr) {
        // 归还连接到池中，让其他线程复用
        pool->returnConnection(conn);
    }
    else {
        // 兜底：如果 pool 为空（异常情况），直接关闭连接
        try {
            conn->close();
            delete conn;
        }
        catch (...) {
            // 析构函数中不抛异常
        }
    }
}

// ============================================================
// ConnectionPool 单例
// ============================================================

ConnectionPool* ConnectionPool::getInstance() {
    // C++11 Magic Static：第一次调用时初始化，线程安全
    static ConnectionPool instance;
    return &instance;
}

// ============================================================
// 构造函数（私有）
// ============================================================

ConnectionPool::ConnectionPool() {
    // 初始化成员变量
    managerThread = nullptr;
    minSize = 0;
    maxSize = 0;
    activeCount = 0;
    idleCount = 0;
    shutdown = false;
    initialized = false;
}

// ============================================================
// 从配置文件初始化连接池
// ============================================================

bool ConnectionPool::initFromConfig(const std::string& configFile) {
    Config cfg;
    if (!cfg.load(configFile)) {
        std::cerr << "连接池初始化失败：无法加载配置文件 " << configFile << std::endl;
        return false;
    }

    // 从配置中读取各项参数
    std::string host = cfg.getString("host");
    std::string user = cfg.getString("user");
    std::string password = cfg.getString("password");
    std::string schema = cfg.getString("schema");
    int minSize = cfg.getInt("min_size", 2);
    int maxSize = cfg.getInt("max_size", 8);

    // 基本校验
    if (host.empty() || user.empty() || schema.empty()) {
        std::cerr << "连接池初始化失败：配置文件中缺少 host/user/schema 等必要参数" << std::endl;
        return false;
    }
    if (minSize <= 0 || maxSize <= 0 || minSize > maxSize) {
        std::cerr << "连接池初始化失败：min_size/max_size 配置不合理（min="
            << minSize << ", max=" << maxSize << "）" << std::endl;
        return false;
    }

    std::cout << "[Config] 读取配置: host=" << host
        << ", user=" << user
        << ", schema=" << schema
        << ", min=" << minSize
        << ", max=" << maxSize << std::endl;

    // 调用原有的 init() 完成初始化
    init(host, user, password, schema, minSize, maxSize);
    return initialized;
}

// ============================================================
// 初始化连接池
// ============================================================

void ConnectionPool::init(const std::string& host, const std::string& user,
    const std::string& password, const std::string& schema,
    int minSize, int maxSize) {
    // 保存连接信息
    this->host = host;
    this->user = user;
    this->password = password;
    this->schema = schema;
    this->minSize = minSize;
    this->maxSize = maxSize;

    do {
        // 创建初始连接（minSize 条）
        for (int i = 0; i < minSize; i++) {
            sql::Connection* conn = createConnection();
            if (conn == nullptr) {
                std::cerr << "创建第 " << (i + 1) << " 条初始连接失败！" << std::endl;
                break;
            }
            connectionQueue.push(conn);
            activeCount++;
            idleCount++;
        }

        // 如果一条都没创建成功，初始化失败
        if (activeCount == 0) {
            std::cerr << "初始化连接池失败：无法创建任何连接！" << std::endl;
            break;
        }

        std::cout << "连接池初始化完成：初始 " << activeCount << " 条连接（min="
            << minSize << ", max=" << maxSize << "）" << std::endl;

        // 启动管理者线程
        managerThread = new std::thread(&ConnectionPool::managerFunc, this);

        initialized = true;
        return;
    } while (0);

    // 初始化失败，清理已创建的连接
    while (!connectionQueue.empty()) {
        sql::Connection* conn = connectionQueue.front();
        connectionQueue.pop();
        try {
            conn->close();
            delete conn;
        }
        catch (...) {}
    }
    activeCount = 0;
    idleCount = 0;
    initialized = false;
}

// ============================================================
// 创建一条新的数据库连接
// ============================================================

sql::Connection* ConnectionPool::createConnection() {
    try {
        sql::mysql::MySQL_Driver* driver = sql::mysql::get_mysql_driver_instance();
        sql::Connection* conn = driver->connect(host, user, password);
        conn->setSchema(schema);
        return conn;
    }
    catch (sql::SQLException& e) {
        std::cerr << "创建连接失败: " << e.what() << std::endl;
        return nullptr;
    }
}

// ============================================================
// 销毁一条连接
// ============================================================

void ConnectionPool::destroyConnection(sql::Connection* conn) {
    if (conn == nullptr) {
        return;
    }
    try {
        conn->close();
        delete conn;
    }
    catch (sql::SQLException& e) {
        std::cerr << "关闭连接时异常: " << e.what() << std::endl;
        delete conn;
    }
}

// ============================================================
// 检测连接是否存活（心跳检测）
// ============================================================

bool ConnectionPool::isConnectionAlive(sql::Connection* conn) {
    if (conn == nullptr) {
        return false;
    }
    // 如果连接已被 MySQL 关闭，isClosed() 返回 true
    if (conn->isClosed()) {
        return false;
    }
    // 尝试执行 SELECT 1 验证连接确实可用
    try {
        sql::Statement* stmt = conn->createStatement();
        sql::ResultSet* res = stmt->executeQuery("SELECT 1");
        delete res;
        delete stmt;
        return true;
    }
    catch (sql::SQLException& e) {
        return false;
    }
}

// ============================================================
// 获取连接（核心方法）
// ============================================================

ConnGuard ConnectionPool::getConnection() {
    poolMutex.lock();

    if (!initialized) {
        poolMutex.unlock();
        std::cerr << "错误：连接池未初始化！" << std::endl;
        // 返回空连接（Deleter 的 pool 为 nullptr，析构时不做任何事）
        return ConnGuard(nullptr, ConnectionDeleter(nullptr));
    }

    while (true) {
        // 情况1：队列中有空闲连接，直接取出
        if (idleCount > 0) {
            sql::Connection* conn = connectionQueue.front();
            connectionQueue.pop();
            idleCount--;

            // 检查这个空闲连接是否还活着
            if (isConnectionAlive(conn)) {
                poolMutex.unlock();
                return ConnGuard(conn, ConnectionDeleter(this));
            }
            else {
                // 连接已死，销毁它，继续循环
                std::cout << "检测到僵死连接，已销毁，重新获取..." << std::endl;
                activeCount--;
                destroyConnection(conn);
                // 不 unlock，继续循环尝试获取
                continue;
            }
        }

        // 情况2：队列为空，但总连接数还没到上限，立即创建新连接
        if (idleCount == 0 && activeCount < maxSize) {
            poolMutex.unlock();
            // 创建连接（IO 操作在锁外面做）
            sql::Connection* conn = createConnection();
            poolMutex.lock();
            if (conn != nullptr) {
                activeCount++;
                poolMutex.unlock();
                std::cout << "thread " << std::this_thread::get_id()
                    << " 创建了新连接（当前活跃: " << activeCount << "）" << std::endl;
                return ConnGuard(conn, ConnectionDeleter(this));
            }
            else {
                // 创建失败，重新尝试
                poolMutex.unlock();
                std::cerr << "创建连接失败，等待1秒后重试..." << std::endl;
                std::this_thread::sleep_for(std::chrono::milliseconds(1000));
                poolMutex.lock();
                continue;
            }
        }

        // 情况3：队列为空，且已达到最大连接数，等待归还
        if (idleCount == 0 && activeCount >= maxSize) {
            std::cout << "thread " << std::this_thread::get_id()
                << " 等待连接归还...（当前活跃: " << activeCount
                << ", 最大: " << maxSize << "）" << std::endl;
            // 等待其他线程归还连接，最多等 3 秒后重新检查
            notEmptyCond.wait(poolMutex);
        }
    }
}

// ============================================================
// 归还连接（由 Deleter 调用，或从 getConnection 中僵死连接的处理）
// ============================================================

void ConnectionPool::returnConnection(sql::Connection* conn) {
    if (conn == nullptr) {
        return;
    }

    poolMutex.lock();

    if (shutdown) {
        // 池正在关闭，直接销毁连接
        poolMutex.unlock();
        destroyConnection(conn);
        return;
    }

    // 放回队列
    connectionQueue.push(conn);
    idleCount++;

    std::cout << "thread " << std::this_thread::get_id()
        << " 归还了一条连接（空闲: " << idleCount
        << ", 活跃: " << activeCount << "）" << std::endl;

    poolMutex.unlock();

    // 通知一个正在等待的线程
    notEmptyCond.notify_one();
}

// ============================================================
// 获取当前活跃连接总数
// ============================================================

int ConnectionPool::getActiveCount() {
    poolMutex.lock();
    int count = activeCount;
    poolMutex.unlock();
    return count;
}

// ============================================================
// 获取当前空闲连接数
// ============================================================

int ConnectionPool::getIdleCount() {
    poolMutex.lock();
    int count = idleCount;
    poolMutex.unlock();
    return count;
}

// ============================================================
// 管理者线程函数
// 职责：定时检查连接池状态，执行扩缩容 + 心跳检测
// ============================================================

void* ConnectionPool::managerFunc(void* arg) {
    ConnectionPool* pool = (ConnectionPool*)arg;

    while (!pool->shutdown) {
        // 每 5 秒检查一次
        std::this_thread::sleep_for(std::chrono::milliseconds(5000));

        pool->poolMutex.lock();

        int idleCount = pool->idleCount;
        int activeCount = pool->activeCount;
        int minSize = pool->minSize;
        int maxSize = pool->maxSize;

        pool->poolMutex.unlock();

        // ===== 1. 扩容检查 =====
        // 如果空闲连接不够（低于最小连接数的一半），且总连接数未达上限，则创建新连接
        if (idleCount < minSize / 2 && activeCount < maxSize) {
            std::cout << "[Manager] 空闲连接不足（空闲: " << idleCount
                << ", 最小: " << minSize << "），开始扩容..." << std::endl;

            int counter = 0;
            for (int i = 0; i < EXPAND_COUNT && activeCount + counter < maxSize; i++) {
                // 创建连接（IO 操作在锁外面做）
                sql::Connection* conn = pool->createConnection();
                if (conn != nullptr) {
                    pool->poolMutex.lock();
                    pool->connectionQueue.push(conn);
                    pool->activeCount++;
                    pool->idleCount++;
                    counter++;
                    pool->poolMutex.unlock();
                }
                else {
                    std::cerr << "[Manager] 创建连接失败，停止扩容" << std::endl;
                    break;
                }
            }

            if (counter > 0) {
                pool->poolMutex.lock();
                pool->poolMutex.unlock();
                // 通知等待的线程有新连接可用
                for (int i = 0; i < counter; i++) {
                    pool->notEmptyCond.notify_one();
                }
                std::cout << "[Manager] 扩容完成，新增 " << counter
                    << " 条连接（当前总连接: " << pool->getActiveCount() << "）" << std::endl;
            }
        }

        // ===== 2. 缩容检查 =====
        // 如果空闲连接过多（超过最小连接数的 2 倍），且总连接数大于最小连接数，则销毁一些空闲连接
        if (idleCount > minSize * 2 && activeCount > minSize) {
            int toDestroy = idleCount - minSize;
            if (toDestroy > EXPAND_COUNT) {
                toDestroy = EXPAND_COUNT;
            }

            std::cout << "[Manager] 空闲连接过多（空闲: " << idleCount
                << "），缩容 " << toDestroy << " 条..." << std::endl;

            for (int i = 0; i < toDestroy; i++) {
                pool->poolMutex.lock();
                if (pool->idleCount > pool->minSize && !pool->connectionQueue.empty()) {
                    sql::Connection* conn = pool->connectionQueue.front();
                    pool->connectionQueue.pop();
                    pool->idleCount--;
                    pool->activeCount--;
                    pool->poolMutex.unlock();
                    pool->destroyConnection(conn);
                }
                else {
                    pool->poolMutex.unlock();
                    break;
                }
            }

            std::cout << "[Manager] 缩容完成（当前总连接: " << pool->getActiveCount() << "）" << std::endl;
        }

        // ===== 3. 心跳检测：检查队列中所有空闲连接是否存活 =====
        pool->poolMutex.lock();
        int queueSize = (int)pool->connectionQueue.size();
        pool->poolMutex.unlock();

        if (queueSize > 0) {
            int deadCount = 0;

            pool->poolMutex.lock();
            // 遍历队列，将存活连接移到新队列，死连接销毁
            std::queue<sql::Connection*> aliveQueue;
            while (!pool->connectionQueue.empty()) {
                sql::Connection* conn = pool->connectionQueue.front();
                pool->connectionQueue.pop();

                if (pool->isConnectionAlive(conn)) {
                    aliveQueue.push(conn);
                }
                else {
                    pool->activeCount--;
                    pool->idleCount--;
                    deadCount++;
                    pool->destroyConnection(conn);
                }
            }
            // 替换队列
            pool->connectionQueue = aliveQueue;
            pool->poolMutex.unlock();

            if (deadCount > 0) {
                std::cout << "[Manager] 心跳检测：清除 " << deadCount
                    << " 条僵死连接" << std::endl;
            }
        }
    }

    std::cout << "[Manager] 管理者线程退出" << std::endl;
    return nullptr;
}

// ============================================================
// 析构函数：优雅关闭连接池
// ============================================================

ConnectionPool::~ConnectionPool() {
    std::cout << "连接池开始关闭..." << std::endl;

    // 1. 设置关闭标志
    poolMutex.lock();
    shutdown = true;
    poolMutex.unlock();

    // 2. 唤醒所有等待的线程，让它们检查 shutdown 标志后退出
    notEmptyCond.notify_all();

    // 3. 等待管理者线程结束
    if (managerThread != nullptr) {
        if (managerThread->joinable()) {
            managerThread->join();
        }
        delete managerThread;
        managerThread = nullptr;
    }

    // 4. 销毁队列中所有剩余连接
    poolMutex.lock();
    while (!connectionQueue.empty()) {
        sql::Connection* conn = connectionQueue.front();
        connectionQueue.pop();
        poolMutex.unlock();
        destroyConnection(conn);
        poolMutex.lock();
    }
    activeCount = 0;
    idleCount = 0;
    poolMutex.unlock();

    std::cout << "连接池已关闭，所有资源已释放" << std::endl;
}
