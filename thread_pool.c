/*
 * 文件名: thread_pool.c
 * 说明:   基于 pthread 互斥锁 + 条件变量的轻量级线程池实现
 */
#include "thread_pool.h"

/* 工作线程主循环：无任务时条件变量休眠，被唤醒后从队头取任务执行 */
void* worker(void *arg)
{
    pool* thread_pool =(pool*)arg;
    while(1)
    {
        pthread_mutex_lock(&thread_pool->mutex);
        /* 无任务且未要求停止时阻塞等待，while 防止虚假唤醒 */
        while(thread_pool->task_head==NULL&&!thread_pool->stop_flag)
        {
            pthread_cond_wait(&thread_pool->cond,&thread_pool->mutex);
        }
        /* 线程池已置停止位且剩余任务已清空，解锁退出 */
        if((thread_pool->task_head==NULL&&thread_pool->stop_flag))
        {
            pthread_mutex_unlock(&thread_pool->mutex);
            break;
        }
        /* 从任务链表头部弹出一个任务，解锁后再执行避免持锁阻塞 */
        task_t* t =thread_pool->task_head;
        thread_pool->task_head =thread_pool->task_head->next;
        pthread_mutex_unlock(&thread_pool->mutex);
        t->task(t->arg);
        free(t);
    }
    pthread_exit(NULL);
    return NULL;
}


/* 向线程池队列尾部投递新任务，并唤醒一个空闲工作线程 */
void task_add(pool*thread_pool,func task,void*arg)
{
    if(!thread_pool||!task||thread_pool->stop_flag)
    return;
    task_t* new_task=malloc(sizeof(task_t));
    if(new_task==NULL)
    {
        printf("malloc error\n");
        return;
    }
    new_task->task=task;
    new_task->arg=arg;
    new_task->next=NULL;
    pthread_mutex_lock(&thread_pool->mutex);
    if(thread_pool->task_head==NULL)
    {
        thread_pool->task_head=new_task;
    }
    else
    {
        task_t*temp=thread_pool->task_head;
        while(temp->next!=NULL)
        {
            temp=temp->next;
        }
        temp->next=new_task;
    }
    pthread_mutex_unlock(&thread_pool->mutex);
    pthread_cond_signal(&thread_pool->cond);
}

/* 初始化线程池并创建指定数量的工作线程 */
pool* pool_create(int thread_pool_num)
{
    if (thread_pool_num <= 0)
        return NULL;
    
    pool* thread_pool = malloc(sizeof(pool));
    if(thread_pool==NULL)
    {
        printf("malloc error\n");
        return NULL;
    }
    pthread_mutex_init(&thread_pool->mutex,NULL);
    pthread_cond_init(&thread_pool->cond,NULL);
    thread_pool->thread_pool_num=thread_pool_num;
    thread_pool->stop_flag=false;
    thread_pool->task_head=NULL;

    pthread_t tid;
    for(int i=0;i<thread_pool_num;i++)
    {
        pthread_create(&tid,NULL,worker,(void*)thread_pool);
    }
    return thread_pool;
}

/* 广播唤醒所有工作线程并回收任务队列与同步对象 */
void pool_destroy(pool*thread_pool)
{
    if(!thread_pool)
    return;
    pthread_mutex_lock(&thread_pool->mutex);
    thread_pool->stop_flag =1;
    pthread_mutex_unlock(&thread_pool->mutex);
    pthread_cond_broadcast(&thread_pool->cond);
    usleep(500000);
    task_t *p = thread_pool->task_head;
    while (p)
    {
        task_t *tmp = p;
        p = p->next;
        free(tmp);
    }
    pthread_mutex_destroy(&thread_pool->mutex);
    pthread_cond_destroy(&thread_pool->cond);
    free(thread_pool);
}


