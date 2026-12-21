/*
 * 文件名: server.c
 * 说明:   智能网关中转服务端主入口
 *         负责连接本地 MQTT Broker 并启动后台事件循环，同时通过 epoll (LT 模式)
 *         管理多路设备 TCP 长连接（端口 9000），每秒执行一次心跳超时巡检。
 */
#include "server_function.h"

/* 在线设备槽位数组（按 index 对应同一台设备的 fd、接收缓冲、活跃时间戳及状态） */
int dev_len[MAX_EVENTS];
int dev_fd[MAX_EVENTS];
char dev_buf[MAX_EVENTS][BUF_SIZE];
time_t dev_time[MAX_EVENTS];
struct dev_msg *dev_msg[MAX_EVENTS];
struct epoll_event events[MAX_EVENTS];
struct mosquitto *mosq;
int dev_num = 0;
int epfd;


int main(void)
{
    /* 忽略 SIGPIPE，防止对端异常断开后写入导致服务端进程退出 */
    signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, NULL, _IONBF, 0);

    /* 1. 初始化 libmosquitto 客户端并连接本地 MQTT Broker */
    mosquitto_lib_init();
    mosq = mosquitto_new("dev->server", true, 0);
    if (mosq == NULL)
    {
        printf("mosq NULL\n");
        return 1;
    }
    mosquitto_connect_callback_set(mosq, connect_callback);
    mosquitto_message_callback_set(mosq, message_callback);
    mosquitto_subscribe_callback_set(mosq, subscribe_callback);
    mosquitto_disconnect_callback_set(mosq, disconnect_callback);
    mosquitto_reconnect_delay_set(mosq, 1, 30, true);
    int rc;
    while ((rc = mosquitto_connect(mosq, "127.0.0.1", 1883, 30)) != MOSQ_ERR_SUCCESS)
    {
        printf("mosquitto_connect error %s\n", mosquitto_strerror(rc));
        sleep(5);
    }
    rc = mosquitto_loop_start(mosq);
    if (rc != MOSQ_ERR_SUCCESS)
    {
        printf("mosquitto_loop_start error %s\n", mosquitto_strerror(rc));
        return 1;
    }

    /* 2. 创建 TCP 监听套接字（开启 SO_REUSEADDR 支持快速重启） */
    int sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd == -1)
    {
        perror("socket");
        exit(1);
    }
    int opt = 1;
    setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(9000);
    server_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    int ret = bind(sockfd, (struct sockaddr *)&server_addr, sizeof(server_addr));
    if (ret == -1)
    {
        perror("bind");
        exit(1);
    }
    ret = listen(sockfd, LISTEN_NUM);
    if (ret == -1)
    {
        perror("listen");
        exit(1);
    }


    /* 3. 创建 epoll 实例并注册监听套接字，进入主事件循环（1s 超时配合心跳巡检） */
    epfd = epoll_create(1);
    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.data.fd = sockfd;
    ev.events = EPOLLIN;
    ret = epoll_ctl(epfd, EPOLL_CTL_ADD, sockfd, &ev);
    memset(events, 0, sizeof(events));
    memset(dev_fd, 0, sizeof(dev_fd));

    while (1)
    {
        int n = epoll_wait(epfd, events, MAX_EVENTS, 1000);
        for (int i = 0; i < n; i++)
        {
            if (events[i].data.fd == sockfd)
            {
                dev_socket_happen(sockfd);
            }
            else
            {
                dev_happen_part(i);
            }
        }
        /* 每次 epoll_wait 返回后触发一次全量心跳超时检查 */
        heart_check();
    }
}