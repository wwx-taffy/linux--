/*
 * 文件名: server_function.h
 * 说明:   中转服务端（epoll TCP <-> MQTT 桥接）协议常量、设备连接结构与接口声明
 */
#ifndef __SERVER_FUNCTION_H__
#define __SERVER_FUNCTION_H__

#include "myheadfile.h"
#define BUF_SIZE 1024                  /* 单连接接收缓冲大小 */
#define MAX_EVENTS 1024                /* epoll 与在线设备数组容量上限 */
#define LISTEN_NUM 5                   /* TCP listen 监听队列长度 */

/* 设备上行消息类型（与设备端定义保持一致） */
#define DEV_SEND_TYPE_HEART '0'        /* 心跳帧 */
#define DEV_SEND_TYPE_STATUS_MSG '1'   /* 即时状态消息 */
#define DEV_SEND_TYPE_ORDER_REPLY '2'  /* 命令执行回执 */
#define DEV_SEND_TYPE_REPORT '3'       /* 周期状态上报 */

/* 服务端下行消息类型 */
#define SERVER_SEND_TYPE_CLOUD_ORDER '0'

#define DEV_TIMEOUT  10                /* 心跳超时阈值（秒），超时判定离线 */
#define DEV_MSG_FLAG_DATA_YES 1        /* 已通过首帧识别出合法 dev_id */
#define DEV_MSG_FLAG_DATA_NO 0         /* 刚建连，尚未收到首帧数据 */
#define Unknown_dev_id -1

/* MQTT 主题定义 */
#define BROKER_TOPIC  "gateway/control/#"
#define SERVER_ID 10086
#define CLOUD_TOPIC "gateway/control/"
#define CLOUD_RECV_DEV_REPLY_TOPIC "gateway/devices/reply/data/"
#define CLOUD_RECV_DEV_REPLY_ERROR_TOPIC "gateway/devices/reply/error/"
#define CLOUD_RECV_DEV_MSG_DATA_TOPIC "gateway/devices/msg/data/"
#define CLOUD_RECV_DEV_MSG_REPORT_TOPIC "gateway/devices/msg/report/"
#define CLOUD_RECV_SERVER_MSG_TOPIC "gateway/server/data"
#define CLOUD_RECV_DEV_EVENT_ONLINE_TOPIC "gateway/devices/event/online/"
#define CLOUD_RECV_DEV_EVENT_OFFLINE_TOPIC "gateway/devices/event/offline/"

/* 单个在线设备的连接与状态上下文 */
struct dev_msg
{
    int dev_id;
    int dev_fd;
    char type;
    int data_len;
    char data[BUF_SIZE];
    int flag;
};


extern int dev_len[MAX_EVENTS];
extern int dev_fd[MAX_EVENTS];
extern char dev_buf[MAX_EVENTS][BUF_SIZE];
extern time_t dev_time[MAX_EVENTS];
extern struct dev_msg* dev_msg[MAX_EVENTS];
extern struct epoll_event events[MAX_EVENTS];
extern struct mosquitto*mosq;
extern int dev_num;
extern int epfd;   

void connect_callback(struct mosquitto *mosq, void *obj, int result);
void message_callback(struct mosquitto *mosq, void *obj, const struct mosquitto_message *message);
void subscribe_callback(struct mosquitto *mosq, void *obj, int mid, int qos_count, const int *granted_qos);
void disconnect_callback(struct mosquitto *mosq, void *obj, int result);
void remove_dev(int index);
void heart_beat(int index);
void heart_check();
bool check_dev_re_ID(int id,int* index);
void dev_socket_happen(int socket);
void dev_happen_part(int i);

#endif