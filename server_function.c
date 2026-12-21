#include "server_function.h"
#include "server_cloud_order_run.h"

pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;

void connect_callback(struct mosquitto *mosq_para, void *obj, int result)
{
    if (result)
    {
        printf("Error: %s\n", mosquitto_strerror(result));
    }
    else
    {
        printf("----Connected----\n");
        mosquitto_subscribe(mosq, NULL, BROKER_TOPIC, 0);
    }
}

void disconnect_callback(struct mosquitto *mosq_para, void *obj, int result)
{
    printf("----Disconnected----\n");
}

void message_callback(struct mosquitto *mosq_para, void *obj, const struct mosquitto_message *message)
{
    (void)mosq_para;
    int cloud_topic_len = strlen(CLOUD_TOPIC);
    if (strlen(message->topic) <= (size_t)cloud_topic_len)
    {
        printf("topic error: [%s]\n", message->topic);
        return;
    }
    const char *topic_buf = message->topic + cloud_topic_len;
    int dev_id = atoi(topic_buf);
    if(dev_id==0)
    {
        printf("topic don't include 100%% num\n");
        return;
    }
    pthread_mutex_lock(&mutex);
    int send_dup=-1;
    for (int i = 0; i < dev_num; i++)
    {
        if (dev_id == (dev_msg[i]->dev_id))
        {
            send_dup=dup(dev_msg[i]->dev_fd);
            break;
        }
    }
    pthread_mutex_unlock(&mutex);
    if (send_dup<0)
    {
        char publish_buf[1024];
        snprintf(publish_buf, sizeof(publish_buf), CLOUD_RECV_DEV_REPLY_ERROR_TOPIC"%d", dev_id);
        char error_buf[1024] = "{\"SRC\":false,\"STATUS\":false,\"MSG\":\"device not connected\"}";
        mosquitto_publish(mosq, NULL, publish_buf, strlen(error_buf), error_buf, 0, false);
        printf("dev_id or 设备未在线 / DEVICE OFFLINE error\n");
        return;
    }
    send_order_msg(dev_id, send_dup, SERVER_SEND_TYPE_CLOUD_ORDER, message->payloadlen, (char *)(message->payload));
    close(send_dup);
    return;
}

void subscribe_callback(struct mosquitto *mosq, void *obj, int mid, int qos_count, const int *granted_qos)
{
    printf("Subscribed Topic Successfully\n");
}

void remove_dev(int index)
{
    struct dev_msg *msg = dev_msg[index];
    int dev_msg_flag_c = dev_msg[index]->flag;
    int dev_msg_fd_c = dev_msg[index]->dev_fd;
    int dev_msg_id_c = dev_msg[index]->dev_id;
    pthread_mutex_lock(&mutex);
    dev_fd[index] = dev_fd[dev_num - 1];
    memset(dev_buf[index], 0, dev_len[index]);
    dev_len[index] = dev_len[dev_num - 1];
    memmove(dev_buf[index], dev_buf[dev_num - 1], dev_len[dev_num - 1]);
    dev_msg[index] = dev_msg[dev_num - 1];
    dev_time[index] = dev_time[dev_num - 1];
    dev_num--;
    pthread_mutex_unlock(&mutex);
    if (dev_msg_flag_c == DEV_MSG_FLAG_DATA_YES)
    {
        /* 所有设备离开设备表都走这个函数(超时、断开、id 重复被替换),
         * 所以下线通知只在这里发一次,heart_check 里不再另发 */

        /* ① 每设备 topic:云端据此把该设备标为离线(机器读) */
        char ev_topic[256];
        char ev_payload[64];
        snprintf(ev_topic, sizeof(ev_topic),
                 CLOUD_RECV_DEV_EVENT_OFFLINE_TOPIC"%d", dev_msg_id_c);
        snprintf(ev_payload, sizeof(ev_payload), "{\"DEV_ONLINE\":false}");
        mosquitto_publish(mosq, NULL, ev_topic, strlen(ev_payload), ev_payload, 0, false);

        /* ② 共享 topic:给操作员看的文字日志(人读) */
        char log_buf[64];
        snprintf(log_buf, sizeof(log_buf), "[设备%d]下线\n", dev_msg_id_c);
        mosquitto_publish(mosq, NULL, CLOUD_RECV_SERVER_MSG_TOPIC, strlen(log_buf), log_buf, 0, false);
    }
    else if (dev_msg_flag_c == DEV_MSG_FLAG_DATA_NO)
    {
        char publish_buf[1024];
        snprintf(publish_buf, sizeof(publish_buf), "未知设备下线\n");
        mosquitto_publish(mosq, NULL, CLOUD_RECV_SERVER_MSG_TOPIC, strlen(publish_buf), publish_buf, 0, false);
    }
    epoll_ctl(epfd, EPOLL_CTL_DEL, dev_msg_fd_c, NULL);
    close(dev_msg_fd_c);
    free(msg);
    char publish_buf[1024];
    snprintf(publish_buf, sizeof(publish_buf), "当前在线设备数量:%d\n", dev_num);
    mosquitto_publish(mosq, NULL,CLOUD_RECV_SERVER_MSG_TOPIC, strlen(publish_buf), publish_buf, 0, false);
}

void heart_beat(int index)
{
    time_t now = time(NULL);
    dev_time[index] = now;
}

void heart_check()
{

    if (dev_num == 0)
    {
        return;
    }
    for (int i = 0; i < dev_num; i++)
    {
        time_t now = time(NULL);
        if (now - dev_time[i] > DEV_TIMEOUT)
        {
            /* 下线通知统一由 remove_dev 发,这里只留一条超时诊断 */
            if (dev_msg[i]->flag == DEV_MSG_FLAG_DATA_NO)
            {
                char publish_buf[1024];
                snprintf(publish_buf, sizeof(publish_buf), "未知设备超时,设备fd:%d\n", dev_msg[i]->dev_fd);
                mosquitto_publish(mosq, NULL, CLOUD_RECV_SERVER_MSG_TOPIC, strlen(publish_buf), publish_buf, 0, false);
            }
            remove_dev(i);
            i--;
        }
    }
}

bool check_dev_re_ID(int id, int *index)
{
    int index_id=*index;
    for (int i = 0; i < dev_num; i++)
    {
        if (i != index_id && (dev_msg[i])->dev_id == id)
        {
            remove_dev(i);
            if(index_id==dev_num)
            {
                *index=i;
            }
            return true;
        }
    }
    return false;
}

void dev_socket_happen(int sockfd)
{
    struct sockaddr_in dev;
    memset(&dev, 0, sizeof(dev));
    socklen_t len = sizeof(dev);
    int dfd = accept(sockfd, (struct sockaddr *)&dev, &len);
    if (dfd == -1)
    {
        perror("accept");
        return;
    }
    if (dev_num >= MAX_EVENTS)
    {
        printf("too many devices\n");
        close(dfd);
        return;
    }
    struct timeval snd_tv;
    snd_tv.tv_sec = 2;
    snd_tv.tv_usec = 0;
    if (setsockopt(dfd, SOL_SOCKET, SO_SNDTIMEO, &snd_tv, sizeof(snd_tv)) < 0)
    {
        perror("setsockopt SO_SNDTIMEO");
    }
    struct epoll_event ev;
    ev.events = EPOLLIN;
    ev.data.fd = dfd;
    epoll_ctl(epfd, EPOLL_CTL_ADD, dfd, &ev);
    dev_msg[dev_num] = malloc(sizeof(struct dev_msg));
    if (dev_msg[dev_num] == NULL)
    {
        printf("malloc error\n");
        close(dfd);
        return;
    }
    dev_fd[dev_num] = dfd;
    dev_len[dev_num] = 0;
    memset(dev_buf[dev_num], 0, BUF_SIZE);
    dev_time[dev_num] = time(NULL);
    pthread_mutex_lock(&mutex);
    dev_msg[dev_num]->dev_fd = dfd;
    dev_msg[dev_num]->flag = DEV_MSG_FLAG_DATA_NO;
    dev_msg[dev_num]->dev_id = Unknown_dev_id;
    dev_num++;
    pthread_mutex_unlock(&mutex);
    char publish_buf[1024];
    snprintf(publish_buf, sizeof(publish_buf), "未知设备上线,当前设备数量:%d\n", dev_num);
    mosquitto_publish(mosq, NULL,CLOUD_RECV_SERVER_MSG_TOPIC, strlen(publish_buf), publish_buf, 0, false);
}

void dev_happen_part(int i)
{
    int index = -1;
    int dfd = events[i].data.fd;
    for (int j = 0; j < dev_num; j++)
    {
        if (dfd == dev_fd[j])
        {
            index = j;
            break;
        }
    }
    if (index == -1)
    {
        char publish_buf[1024];
        snprintf(publish_buf, sizeof(publish_buf), "unknown error(index=-1)\n");
        mosquitto_publish(mosq, NULL, CLOUD_RECV_SERVER_MSG_TOPIC, strlen(publish_buf), publish_buf, 0, false);
        return;
    }
    if (events[i].events & (EPOLLERR | EPOLLHUP))
    {
        remove_dev(index);
        return;
    }
    if (events[i].events & EPOLLIN)
    {
        int ret = read(dfd, dev_buf[index] + dev_len[index], BUF_SIZE - dev_len[index]);
        if (ret <= 0)
        {
            if (ret < 0)
            {
                char publish_buf[1024];
                snprintf(publish_buf, sizeof(publish_buf), "read perror\n");
                mosquitto_publish(mosq, NULL, CLOUD_RECV_SERVER_MSG_TOPIC, strlen(publish_buf), publish_buf, 0, false);
            }
            remove_dev(index);
            return;
        }
        dev_len[index] += ret;
        if (dev_len[index] < 9)
        {
            return;
        }
        int dev_id;
        char dev_type;
        int dev_data_len;
        if (dev_len[index] > BUF_SIZE)
        {
            char publish_buf[1024];
            snprintf(publish_buf, sizeof(publish_buf), "Error:Data length is too long");
            mosquitto_publish(mosq, NULL,CLOUD_RECV_SERVER_MSG_TOPIC, strlen(publish_buf), publish_buf, 0, false);
            remove_dev(index);
            return;
        }
        while (dev_len[index] >= 9)
        {
            memcpy(&dev_id, dev_buf[index], 4);
            memcpy(&dev_type, dev_buf[index] + 4, 1);
            memcpy(&dev_data_len, dev_buf[index] + 5, 4);
            dev_id = ntohl(dev_id);
            dev_data_len = ntohl(dev_data_len);
            if (dev_data_len > BUF_SIZE - 9 || dev_data_len < 0)
            {
                char publish_buf[1024];
                snprintf(publish_buf, sizeof(publish_buf), "[ERROR] dev_data_len>BUF_SIZE or dev_data_len <0\n");
                mosquitto_publish(mosq, NULL, CLOUD_RECV_SERVER_MSG_TOPIC, strlen(publish_buf), publish_buf, 0, false);
                remove_dev(index);
                break;
            }
            if (dev_len[index] < dev_data_len + 9)
            {
                break;
            }
            char dev_data[BUF_SIZE];
            memset(dev_data, 0, BUF_SIZE);
            memcpy(dev_data, dev_buf[index] + 9, dev_data_len);
            dev_data[dev_data_len] = '\0';

            if (dev_msg[index]->flag == DEV_MSG_FLAG_DATA_NO)
            {

                pthread_mutex_lock(&mutex);
                dev_msg[index]->flag = DEV_MSG_FLAG_DATA_YES;
                strcpy(dev_msg[index]->data, dev_data);
                dev_msg[index]->data_len = dev_data_len;
                dev_msg[index]->type = dev_type;
                dev_msg[index]->dev_id = dev_id;
                pthread_mutex_unlock(&mutex);
                char publish_buf[1024];
                if (check_dev_re_ID(dev_id, &index))
                    snprintf(publish_buf, sizeof(publish_buf), "已获取未知设备信息,但新设备的id与已有的设备id重复,现保留新的设备去除了旧设备,设备id为:%d\n", dev_id);
                else
                    snprintf(publish_buf, sizeof(publish_buf), "已获取未知设备信息,设备id为:%d\n", dev_id);
                
                mosquitto_publish(mosq, NULL, CLOUD_RECV_SERVER_MSG_TOPIC, strlen(publish_buf), publish_buf, 0, false);

                /* 设备上线事件(机器读)：云端据此立刻把该设备加回列表，不必等下一次 60 秒上报。
                 * 必须放在 check_dev_re_ID 之后 —— 那里可能刚因 id 重复发过 offline，
                 * 顺序反了云端会停在"离线"。 */
                char online_topic[256];
                char online_payload[64];
                snprintf(online_topic, sizeof(online_topic),
                         CLOUD_RECV_DEV_EVENT_ONLINE_TOPIC"%d", dev_id);
                snprintf(online_payload, sizeof(online_payload), "{\"DEV_ONLINE\":true}");
                mosquitto_publish(mosq, NULL, online_topic, strlen(online_payload), online_payload, 0, false);
            }
            if (dev_type == DEV_SEND_TYPE_HEART)
            {
                heart_beat(index);
            }
            else if (dev_type == DEV_SEND_TYPE_STATUS_MSG)
            {
                char dev_topic[1024];
                snprintf(dev_topic, sizeof(dev_topic),
                         CLOUD_RECV_DEV_MSG_DATA_TOPIC"%d", dev_id);
                mosquitto_publish(mosq, NULL, dev_topic, dev_data_len, dev_data, 0, false);
            }
            else if (dev_type == DEV_SEND_TYPE_ORDER_REPLY)
            {
                char dev_topic[1024];
                snprintf(dev_topic, sizeof(dev_topic),
                         CLOUD_RECV_DEV_REPLY_TOPIC"%d", dev_id);
                mosquitto_publish(mosq, NULL, dev_topic, dev_data_len, dev_data, 0, false);
            }
            else if (dev_type == DEV_SEND_TYPE_REPORT)
            {
                char dev_topic[1024];
                snprintf(dev_topic, sizeof(dev_topic),
                        CLOUD_RECV_DEV_MSG_REPORT_TOPIC"%d", dev_id);
                mosquitto_publish(mosq, NULL, dev_topic, dev_data_len, dev_data, 0, false);
            }

            memmove(dev_buf[index], dev_buf[index] + dev_data_len + 9, dev_len[index] - dev_data_len - 9);
            dev_len[index] = dev_len[index] - dev_data_len - 9;
        }
    }
    return;
}
