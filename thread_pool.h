/*
 * 文件名: thread_pool.h
 * 说明:   轻量级 POSIX 线程池接口定义（供设备端异步执行耗时阻塞任务，如 DHT11 在线检测）
 */
#ifndef  __THREADPOOL__
#define __THREADPOOL__
#include "myheadfile.h"

/* 任务回调函数指针类型 */
typedef void (*func)(void *arg);

/* 任务队列节点（单向链表） */
typedef struct task_t
{
    func task;
    void*arg;
    struct task_t *next;
}task_t;

/* 线程池控制块 */
typedef struct pool
{
    pthread_mutex_t mutex;  /* 保护任务队列与退出标志 */
    pthread_cond_t  cond;   /* 有新任务或销毁时唤醒工作线程 */

    int thread_pool_num;    /* 工作线程数量 */
    bool stop_flag;         /* 线程池停止标志 */
    task_t* task_head;      /* 任务链表头指针 */
}pool;

extern pool*thread_pool;

void* worker(void *arg);                                  /* 工作线程入口函数 */
void task_add(pool*thread_pool,func task,void*arg);       /* 投递任务到队列尾部 */
pool* pool_create(int thread_pool_num);                   /* 创建并启动线程池 */
void pool_destroy(pool*thread_pool);                      /* 通知工作线程退出并释放资源 */
#endif 



