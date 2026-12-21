#ifndef __SERVER_FUNCTION_H__
#define __SERVER_FUNCTION_H__

#include "myheadfile.h"
#define BUF_SIZE 1024
#define MAX_EVENTS 1024
#define LISTEN_NUM 5

#define DEV_SEND_TYPE_HEART '0'
#define DEV_SEND_TYPE_STATUS_MSG '1'
#define DEV_SEND_TYPE_ORDER_REPLY '2'
#define DEV_SEND_TYPE_REPORT '3'


#define SERVER_SEND_TYPE_CLOUD_ORDER '0'



#define DEV_TIMEOUT  10
#define DEV_MSG_FLAG_DATA_YES 1
#define DEV_MSG_FLAG_DATA_NO 0
#define Unknown_dev_id -1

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