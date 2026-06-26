#include "task.h"

// ====================================================================
// Task 实现
// ====================================================================
Task::Task(void(*f)(void*), void* a) {
    func = f;
    arg = a;
}

Task::Task() {
    func = nullptr;
    arg = nullptr;
}

// ====================================================================
// TaskQueue 实现
// ====================================================================
void TaskQueue::addTask(Task task) {
    mutex.lock();
    tasks.push(task);
    mutex.unlock();
}

Task TaskQueue::takeTask() {
    Task t;
    mutex.lock();
    if (tasks.size() > 0) {
        t = tasks.front();
        tasks.pop();
    }
    mutex.unlock();
    return t;
}

int TaskQueue::getTaskSize() {
    return (int)tasks.size();
}

// ====================================================================
// ThreadPool 构造
// ====================================================================
ThreadPool::ThreadPool(int min, int max) {
    taskQ = new TaskQueue();
    workers = nullptr;

    do {
        workers = new std::thread * [max];
        if (workers == nullptr) {
            std::cout << "[Pool] 工作线程分配内存失败" << std::endl;
            break;
        }
        memset(workers, 0, sizeof(std::thread*) * max);

        exited = new bool[max]();   // 全初始化为 false

        maxNum = max;
        minNum = min;
        liveNum = min;
        busyNum = 0;
        exitNum = 0;
        shutdown = false;

        // 启动管理者线程
        manager = new std::thread(&ThreadPool::managerfun, this);

        // 启动 minNum 个工作线程
        for (int i = 0; i < min; i++) {
            workers[i] = new std::thread(&ThreadPool::workerfun, this);
        }
        return;
    } while (0);

    // 失败时释放
    if (workers) delete[] workers;
    if (exited)  delete[] exited;
    if (taskQ)   delete taskQ;
}

// ====================================================================
// 工作线程函数
// ====================================================================
void ThreadPool::workerfun(void* arg) {
    ThreadPool* pool = (ThreadPool*)arg;

    while (true) {
        pool->mutexpool.lock();
        bool shouldExit = false;

        while (pool->taskQ->getTaskSize() == 0 && !pool->shutdown) {
            pool->notEmpty.wait(pool->mutexpool);

            if (pool->exitNum > 0) {
                pool->exitNum--;
                if (pool->liveNum > pool->minNum) {
                    pool->liveNum--;
                    pool->mutexpool.unlock();
                    pool->threadExit();
                    shouldExit = true;
                    break;
                }
            }
        }

        if (shouldExit) break;

        if (pool->shutdown) {
            pool->mutexpool.unlock();
            pool->threadExit();
            break;
        }

        Task task = pool->taskQ->takeTask();
        pool->busyNum++;
        pool->mutexpool.unlock();

        // ── 执行任务 ──
        // 注意：不在这里 delete task.arg，由调用者决定生命周期
        if (task.func) {
            task.func(task.arg);
        }

        pool->mutexpool.lock();
        pool->busyNum--;
        pool->mutexpool.unlock();
    }
}

// ====================================================================
// 线程退出清理
// ====================================================================
void ThreadPool::threadExit() {
    auto id = std::this_thread::get_id();
    for (int i = 0; i < maxNum; i++) {
        if (workers[i] && workers[i]->get_id() == id) {
            // 标记退出，保留 workers[i] 指针，析构时统一 delete
            exited[i] = true;
            break;
        }
    }
}

// ====================================================================
// 管理者线程函数（每 3 秒动态调整线程数）
// ====================================================================
void ThreadPool::managerfun(void* arg) {
    ThreadPool* pool = (ThreadPool*)arg;

    while (!pool->shutdown) {
        std::this_thread::sleep_for(std::chrono::seconds(3));
        pool->mutexpool.lock();
        int queueSize = pool->taskQ->getTaskSize();
        int liveNum = pool->liveNum;
        int busyNum = pool->busyNum;
        pool->mutexpool.unlock();

        // 任务多 → 扩容
        if (queueSize > liveNum && liveNum < pool->maxNum) {
            pool->mutexpool.lock();
            int counter = 0;
            for (int i = 0; i < pool->maxNum && counter < NUMBER && pool->liveNum < pool->maxNum; i++) {
                if (pool->exited[i]) {
                    // 旧线程已退出，join 确保完全结束，再释放对象、创建新线程
                    if (pool->workers[i]->joinable()) {
                        pool->workers[i]->join();
                    }
                    delete pool->workers[i];
                    pool->workers[i] = new std::thread(&ThreadPool::workerfun, pool);
                    pool->exited[i] = false;
                    pool->liveNum++;
                    counter++;
                }
            }
            pool->mutexpool.unlock();
        }

        // 任务少 → 缩容
        if (busyNum * 2 < liveNum && liveNum > pool->minNum) {
            pool->mutexpool.lock();
            pool->exitNum = NUMBER;
            pool->mutexpool.unlock();
            for (int i = 0; i < NUMBER; i++) {
                pool->notEmpty.notify_one();
            }
        }
    }
}

// ====================================================================
// 添加任务
// ====================================================================
void ThreadPool::addTask(Task task) {
    if (shutdown) return;
    taskQ->addTask(task);
    notEmpty.notify_one();
}

// ====================================================================
// 状态查询
// ====================================================================
int ThreadPool::getAliveNum() {
    mutexpool.lock();
    int n = liveNum;
    mutexpool.unlock();
    return n;
}

int ThreadPool::getBusyNum() {
    mutexpool.lock();
    int n = busyNum;
    mutexpool.unlock();
    return n;
}

// ====================================================================
// 析构
// ====================================================================
ThreadPool::~ThreadPool() {
    shutdown = true;
    manager->join();
    delete manager;
    manager = nullptr;

    // 唤醒所有工作线程，让它们退出（notify 过量无害）
    for (int i = 0; i < maxNum; i++) {
        notEmpty.notify_one();
    }

    // 回收所有工作线程（含已退出的，不会遗漏）
    for (int i = 0; i < maxNum; i++) {
        if (workers[i]) {
            if (!exited[i] && workers[i]->joinable()) {
                workers[i]->join();
            }
            delete workers[i];
            workers[i] = nullptr;
        }
    }

    delete[] workers;
    workers = nullptr;

    delete[] exited;
    exited = nullptr;

    delete taskQ;
    taskQ = nullptr;
}
