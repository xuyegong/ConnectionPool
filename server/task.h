#ifndef __TASK_H__
#define __TASK_H__

#include <iostream>
#include <queue>
#include <mutex>
#include <thread>
#include <condition_variable>
#include <string.h>
#include <chrono>

// ── 任务类 ──
class Task {
public:
    void* arg;                  // 任务参数
    void(*func)(void*);         // 任务函数指针

    Task(void(*f)(void*), void* a);
    Task();
};

// ── 任务队列（线程安全） ──
class TaskQueue {
    std::queue<Task> tasks;
    std::mutex mutex;
public:
    void addTask(Task task);
    Task takeTask();
    int  getTaskSize();
};

// ── 线程池 ──
class ThreadPool {
    TaskQueue* taskQ;         // 任务队列
    std::thread* manager;       // 管理者线程
    std::thread** workers;      // 工作线程数组
    int minNum;                 // 最小线程数
    int maxNum;                 // 最大线程数
    int busyNum;                // 忙线程数
    int liveNum;                // 存活线程数
    int exitNum;                // 待销毁线程数
    std::mutex mutexpool;       // 池锁
    std::condition_variable_any notEmpty;  // 任务队列非空信号
    bool shutdown;              // 是否关闭线程池
    bool* exited;               // 工作线程退出标记（解决缩容时的线程对象泄漏）

    static void workerfun(void* arg);   // 工作线程函数
    static void managerfun(void* arg);  // 管理者线程函数
    void threadExit();                  // 线程退出清理
    static const int NUMBER = 2;        // 每次增减线程数

public:
    ThreadPool(int min, int max);
    void addTask(Task task);
    int  getBusyNum();
    int  getAliveNum();
    ~ThreadPool();
};

#endif
