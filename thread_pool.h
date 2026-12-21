#ifndef  __THREADPOOL__
#define __THREADPOOL__
#include "myheadfile.h"
typedef void (*func)(void *arg);
typedef struct task_t
{
    func task;
    void*arg;
    struct task_t *next;
}task_t;

typedef struct pool
{
    pthread_mutex_t mutex;
    pthread_cond_t  cond;

    int thread_pool_num;
    bool stop_flag;
    task_t* task_head;
}pool;
extern pool*thread_pool;
void* worker(void *arg);
void task_add(pool*thread_pool,func task,void*arg);
pool* pool_create(int thread_pool_num);
void pool_destroy(pool*thread_pool);
#endif 



