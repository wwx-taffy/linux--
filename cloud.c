/*
 * 文件名: cloud.c
 * 说明:   智能网关命令行测试云端（MQTT 客户端）
 *         用于订阅所有设备上行状态、周期上报、命令回执及上下线事件，
 *         通过 cJSON 解析并缓存各设备最新状态，支持终端交互下发带递增单号的控制指令。
 */
#include "myheadfile.h"
#include <cjson/cJSON.h>
#define CLOUD_TOPIC "gateway/control/"
#define CLOUD_RECV_DEV_REPLY_TOPIC "gateway/devices/reply/data/+"
#define CLOUD_RECV_DEV_REPLY_ERROR_TOPIC "gateway/devices/reply/error/+"
#define CLOUD_RECV_DEV_MSG_DATA_TOPIC "gateway/devices/msg/data/+"
#define CLOUD_RECV_DEV_MSG_REPORT_TOPIC "gateway/devices/msg/report/+"
#define CLOUD_RECV_SERVER_MSG_TOPIC "gateway/server/data"
#define CLOUD_RECV_DEV_EVENT_OFFLINE_TOPIC "gateway/devices/event/offline/+"
#define CLOUD_RECV_DEV_EVENT_ONLINE_TOPIC "gateway/devices/event/online/+"
#define CONTAINER_MAX 1024
int cloud_topic_len;
char dev_buf[1024];
char order_buf[1024];
FILE *fp_recv;
FILE *fp_order;
FILE *fp_report;
long long ORDER_ID = 0;
struct device_state *device_Container[CONTAINER_MAX];
int Container_count = 0;
/* 单个设备的云端状态镜像结构体 */
struct device_state
{
    int dev_id;
    int inited;
    int online;

    int led;
    int dht11;
    int dht11_online;

    int temp, temp_null;
    int hum, hum_null;

    int relay[8];

    /* 最近一条回执 —— 给界面显示用 */
    char last_order_id[16];
    int last_status;
    char last_msg[128];
    char last_src[16];       /* "server" = 服务端投递失败；空串 = 设备回执 */

    /* 我最近发出去的单号 —— 用来识别过期回执 */
    char sent_order_id[16];
    char sent_order_msg[128];
    time_t last_seen;
};

/* 查找或新建设备状态镜像槽位，返回对应下标 */
int push_Container(int id)
{
    for (int i = 0; i < Container_count; i++)
    {
        if (id == (device_Container[i]->dev_id))
            return i;
    }
    if (Container_count >= CONTAINER_MAX)
    {
        fprintf(fp_recv, "容器已满(%d)，丢弃设备 %d\n", CONTAINER_MAX, id);
        fflush(fp_recv);
        return -1;
    }
    struct device_state *temp = calloc(1, sizeof(struct device_state));
    if (temp == NULL)
    {
        fprintf(fp_recv, "calloc 失败，丢弃设备 %d\n", id);
        fflush(fp_recv);
        return -1;
    }
    temp->dev_id = id;
    temp->online = 1;
    device_Container[Container_count] = temp;
    Container_count++;

    return Container_count - 1;
}

/* 设备下线时从状态容器中移除并释放内存（尾部交换 O(1) 删除） */
void remove_dev(int num)
{
    if (num + 1 < Container_count)
    {
        struct device_state *temp = device_Container[num];
        device_Container[num] = device_Container[Container_count - 1];
        Container_count--;
        free(temp);
    }
    else
    {
        free(device_Container[num]);
        Container_count--;
    }
    return;
}

/* 使用 cJSON 解析设备上行 JSON 负载并更新内存中的设备状态快照 */
void json_Analysis(int num, char *json)
{
    cJSON *root = cJSON_Parse(json);
    cJSON *it;
    if (root == NULL)
    {
        printf("解析失败，出错位置: %s\n", cJSON_GetErrorPtr());
        return;
    }
    it = cJSON_GetObjectItem(root, "DEV_ONLINE");
    if (it != NULL)
        device_Container[num]->online = cJSON_IsTrue(it);
    if (device_Container[num]->online == 0)
    {
        remove_dev(num);
        cJSON_Delete(root);
        return;
    }
    it = cJSON_GetObjectItem(root, "LED");
    if (it != NULL)
        device_Container[num]->led = cJSON_IsTrue(it);

    it = cJSON_GetObjectItem(root, "DHT11");
    if (it != NULL)
        device_Container[num]->dht11 = cJSON_IsTrue(it);

    it = cJSON_GetObjectItem(root, "DHT11_ONLINE");
    if (it != NULL)
        device_Container[num]->dht11_online = cJSON_IsTrue(it);

    it = cJSON_GetObjectItem(root, "TEMP");
    if (it != NULL)
    {
        if (cJSON_IsNull(it))
            device_Container[num]->temp_null = 1;
        else
        {
            device_Container[num]->temp = it->valueint;
            device_Container[num]->temp_null = 0;
        }
    }

    it = cJSON_GetObjectItem(root, "HUM");
    if (it != NULL)
    {
        if (cJSON_IsNull(it))
            device_Container[num]->hum_null = 1;
        else
        {
            device_Container[num]->hum = it->valueint;
            device_Container[num]->hum_null = 0;
        }
    }

    if ((it = cJSON_GetObjectItem(root, "relay")) != NULL)
    {
        int n = cJSON_GetArraySize(it);
        for (int i = 0; i < 8; i++)
            device_Container[num]->relay[i] =
                (i < n) ? cJSON_GetArrayItem(it, i)->valueint : 0;
    }

    if ((it = cJSON_GetObjectItem(root, "ORDER ID")) != NULL && cJSON_IsString(it))
    {
        snprintf(device_Container[num]->last_order_id,
                 sizeof(device_Container[num]->last_order_id),
                 "%s", it->valuestring);
        /* 只有设备回执才带 ORDER ID —— 顺便把服务端标记清掉 */
        device_Container[num]->last_src[0] = '\0';
    }

    if ((it = cJSON_GetObjectItem(root, "STATUS")) != NULL)
        device_Container[num]->last_status = cJSON_IsTrue(it);

    if ((it = cJSON_GetObjectItem(root, "MSG")) != NULL && cJSON_IsString(it))
        snprintf(device_Container[num]->last_msg,
                 sizeof(device_Container[num]->last_msg),
                 "%s", it->valuestring);
    /* 来源标记：服务端错误带 "SRC":"server"，界面据此不把它绑到 ORDER ID 上。
     * 设备回执的标记清空已在上面 ORDER ID 分支里做了。 */
    if ((it = cJSON_GetObjectItem(root, "SRC")) != NULL && cJSON_IsString(it))
        snprintf(device_Container[num]->last_src,
                 sizeof(device_Container[num]->last_src),
                 "%s", it->valuestring);

    device_Container[num]->inited = 1;
    cJSON_Delete(root);
}

/* MQTT 连接成功回调：订阅设备回复、状态、上报、上下线及服务端日志主题 */
void connect_callback(struct mosquitto *mosq, void *obj, int result)
{
    if (result == 0)
    {
        printf("Connect to broker successful\n");
        mosquitto_subscribe(mosq, NULL, CLOUD_RECV_DEV_REPLY_TOPIC, 2);
        mosquitto_subscribe(mosq, NULL, CLOUD_RECV_DEV_REPLY_ERROR_TOPIC, 2);
        mosquitto_subscribe(mosq, NULL, CLOUD_RECV_DEV_MSG_DATA_TOPIC, 2);
        mosquitto_subscribe(mosq, NULL, CLOUD_RECV_DEV_MSG_REPORT_TOPIC, 2);
        mosquitto_subscribe(mosq, NULL, CLOUD_RECV_DEV_EVENT_OFFLINE_TOPIC, 2);
        mosquitto_subscribe(mosq, NULL, CLOUD_RECV_DEV_EVENT_ONLINE_TOPIC, 2);
        mosquitto_subscribe(mosq, NULL, CLOUD_RECV_SERVER_MSG_TOPIC, 0);
    }
    else
    {
        printf("connect to broker fail\n");
    }
}
/* MQTT 消息接收回调：从主题后缀提取设备 ID 并交给 json_Analysis 更新状态，服务端消息直接写日志 */
void message_callback(struct mosquitto *mosq, void *userdata, const struct mosquitto_message *message)
{
    time_t t = time(NULL);
    struct tm *lt = localtime(&t);
    char time_buf[64];
    snprintf(time_buf, 64,
             "%04d-%02d-%02d %02d:%02d:%02d\n",
             lt->tm_year + 1900,
             lt->tm_mon + 1,
             lt->tm_mday,
             lt->tm_hour,
             lt->tm_min,
             lt->tm_sec);
    if (strncmp(message->topic, CLOUD_RECV_DEV_REPLY_TOPIC, strlen(CLOUD_RECV_DEV_REPLY_TOPIC) - 1) == 0 || strncmp(message->topic, CLOUD_RECV_DEV_REPLY_ERROR_TOPIC, strlen(CLOUD_RECV_DEV_REPLY_ERROR_TOPIC) - 1) == 0 || strncmp(message->topic, CLOUD_RECV_DEV_MSG_DATA_TOPIC, strlen(CLOUD_RECV_DEV_MSG_DATA_TOPIC) - 1) == 0 || strncmp(message->topic, CLOUD_RECV_DEV_MSG_REPORT_TOPIC, strlen(CLOUD_RECV_DEV_MSG_REPORT_TOPIC) - 1) == 0 || strncmp(message->topic, CLOUD_RECV_DEV_EVENT_OFFLINE_TOPIC, strlen(CLOUD_RECV_DEV_EVENT_OFFLINE_TOPIC) - 1) == 0 || strncmp(message->topic, CLOUD_RECV_DEV_EVENT_ONLINE_TOPIC, strlen(CLOUD_RECV_DEV_EVENT_ONLINE_TOPIC) - 1) == 0)
    {
        int id_temp;
        if (strncmp(message->topic, CLOUD_RECV_DEV_REPLY_TOPIC, strlen(CLOUD_RECV_DEV_REPLY_TOPIC) - 1) == 0)
            id_temp = atoi((message->topic) + strlen(CLOUD_RECV_DEV_REPLY_TOPIC) - 1);
        else if (strncmp(message->topic, CLOUD_RECV_DEV_REPLY_ERROR_TOPIC, strlen(CLOUD_RECV_DEV_REPLY_ERROR_TOPIC) - 1) == 0)
            id_temp = atoi((message->topic) + strlen(CLOUD_RECV_DEV_REPLY_ERROR_TOPIC) - 1);
        else if (strncmp(message->topic, CLOUD_RECV_DEV_MSG_DATA_TOPIC, strlen(CLOUD_RECV_DEV_MSG_DATA_TOPIC) - 1) == 0)
            id_temp = atoi((message->topic) + strlen(CLOUD_RECV_DEV_MSG_DATA_TOPIC) - 1);
        else if (strncmp(message->topic, CLOUD_RECV_DEV_EVENT_OFFLINE_TOPIC, strlen(CLOUD_RECV_DEV_EVENT_OFFLINE_TOPIC) - 1) == 0)
            id_temp = atoi((message->topic) + strlen(CLOUD_RECV_DEV_EVENT_OFFLINE_TOPIC) - 1);
        else if (strncmp(message->topic, CLOUD_RECV_DEV_EVENT_ONLINE_TOPIC, strlen(CLOUD_RECV_DEV_EVENT_ONLINE_TOPIC) - 1) == 0)
            id_temp = atoi((message->topic) + strlen(CLOUD_RECV_DEV_EVENT_ONLINE_TOPIC) - 1);
        else
            id_temp = atoi((message->topic) + strlen(CLOUD_RECV_DEV_MSG_REPORT_TOPIC) - 1);

        int Container_num = push_Container(id_temp);
        if (Container_num < 0)
            return;
        char json_buf[256];
        snprintf(json_buf, sizeof(json_buf), "%.*s", message->payloadlen, (char *)(message->payload));
        json_Analysis(Container_num, json_buf);
    }
    else
    {
        fprintf(fp_recv, "RECEIVE:  topic:%s   message: %.*s     %s\n", message->topic, message->payloadlen, (char *)(message->payload), time_buf);
        fflush(fp_recv);
    }
}

/* MQTT 订阅完成回调 */
void subscribe_callback(struct mosquitto *mosq, void *obj, int mid, int qos_count, const int *granted_qos)
{
    printf("Subscribe success\n");
}

/* 将云端发出的控制指令按时间戳记录到本地日志文件 */
void order_write_log(char *buf)
{
    time_t t = time(NULL);
    struct tm *lt = localtime(&t);
    char time_buf[64];
    snprintf(time_buf, 64,
             "%04d-%02d-%02d %02d:%02d:%02d\n",
             lt->tm_year + 1900,
             lt->tm_mon + 1,
             lt->tm_mday,
             lt->tm_hour,
             lt->tm_min,
             lt->tm_sec);
    fprintf(fp_order, "send order:  %s\n    %s", buf, time_buf);
    fflush(fp_order);
}
int main()
{

    fp_recv = fopen("./cloud-recv_dev-msg.log", "a+");
    if (fp_recv == NULL)
    {
        printf("open file error\n");
        return -1;
    }

    fp_order = fopen("./cloud-order to dev.log", "a+");
    if (fp_order == NULL)
    {
        printf("open file error\n");
        return -1;
    }

    fp_report = fopen("./cloud-recv report.log", "a+");
    if (fp_report == NULL)
    {
        printf("open file error\n");
        return -1;
    }
    mosquitto_lib_init();
    struct mosquitto *mosq = mosquitto_new("cloud", true, NULL);
    if (mosq == NULL)
    {
        printf("Error: mosquitto_new\n");
        return -1;
    }
    mosquitto_connect_callback_set(mosq, connect_callback);
    mosquitto_message_callback_set(mosq, message_callback);
    mosquitto_subscribe_callback_set(mosq, subscribe_callback);
    int rc = mosquitto_connect(mosq, "127.0.0.1", 1883, 60);
    if (rc != MOSQ_ERR_SUCCESS)
    {
        printf("connect failed: %s\n", mosquitto_strerror(rc));
        return -1;
    }
    mosquitto_loop_start(mosq);
    snprintf(dev_buf, sizeof(dev_buf), CLOUD_TOPIC);
    cloud_topic_len = strlen(dev_buf);
    char buf[1024];

    sleep(1);
    while (1)
    {
        printf("输入指令\n");
        memset(buf, 0, 1024);
        if (fgets(buf, 1024, stdin) == NULL)
        {
            printf("输入错误\n");
            break;
        }
        if (strcmp(buf, "切换操作设备\n") == 0 || strcmp(buf, "切换操作设备") == 0 || strcmp(buf, "输入操作设备\n") == 0)
        {
            printf("请输入设备id:");
            int dev_id;
            int c;
            if (scanf("%d", &dev_id) != 1)
            {
                printf("id 输入错误\n");
                while ((c = getchar()) != '\n' && c != EOF)
                    ;
                continue;
            }
            snprintf(dev_buf + cloud_topic_len, sizeof(dev_buf) - cloud_topic_len, "%d", dev_id);
            while ((c = getchar()) != '\n' && c != EOF)
                ;
            printf("设备输入成功\n");
        }
        else if (strncmp(buf, "order:", 6) == 0)
        {
            int len = strlen(dev_buf);
            if (len <= cloud_topic_len)
            {
                printf("未输入操作设备或输入错误\n");
                continue;
            }
            buf[strcspn(buf, "\n")] = '\0';
            if (strlen(buf + 6) <= 0)
            {
                printf("操作为空\n");
                continue;
            }
            snprintf(order_buf, sizeof(order_buf), "[%06lld]%s", ORDER_ID, buf + 6);
            order_write_log(order_buf);
            mosquitto_publish(mosq, NULL, dev_buf, strlen(order_buf), order_buf, 2, false);
            ORDER_ID++;
        }
        else
        {
            printf("请输入正确的指令\n");
        }
    }
}