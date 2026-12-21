#include "thread_pool.h"

void* worker(void *arg)
{
    pool* thread_pool =(pool*)arg;
    while(1)
    {
        pthread_mutex_lock(&thread_pool->mutex);
        while(thread_pool->task_head==NULL&&!thread_pool->stop_flag)
        {
            pthread_cond_wait(&thread_pool->cond,&thread_pool->mutex);
        }
        if((thread_pool->task_head==NULL&&thread_pool->stop_flag))
        {
            pthread_mutex_unlock(&thread_pool->mutex);
            break;
        }
        task_t* t =thread_pool->task_head;
        thread_pool->task_head =thread_pool->task_head->next;
        pthread_mutex_unlock(&thread_pool->mutex);
        t->task(t->arg);
        free(t);
    }
    pthread_exit(NULL);
    return NULL;
}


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


