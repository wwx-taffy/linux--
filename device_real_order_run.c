/*
 * 文件名: device_real_order_run.c
 * 说明:   设备端指令执行与 RS485 Modbus RTU 继电器驱动业务实现
 *         - 维护本地外设软件状态表（LED / DHT11）
 *         - 执行 LED、DHT11 开关与主动检测指令（耗时 10 秒的在线检测异步投入线程池）
 *         - 配置串口与 select 超时读取，封装单路/全开/全关/查询 Modbus RTU 帧并校验回包
 */
#include "device_real_headfile.h"
#include "thread_pool.h"
#define DEV_PACKAGE_NUM_MAX 1024
int SINGLE = 2086175721;                 /* 标识单路继电器控制命令（FC05）的特殊序号值 */
struct dev_package_msg dev_package_msg[1024];
int dev_package_num = 0;
int WRContainer[WRFD_SIZE + 1];
int WR_COUNT = 0;
struct timeval tv;
fd_set rfds;

/* 检查外设状态槽位是否越界 */
void check_num(int num)
{
    if (num >= DEV_PACKAGE_NUM_MAX)
    {
        printf("dev_package_num is over\n");
        exit(1);
    }
    return;
}

/* 初始化本地外设状态对象（0 号槽为 LED，1 号槽为 DHT11） */
void dev_package_init()
{
    memset(dev_package_msg, 0, sizeof(dev_package_msg));
    dev_package_num = 0;
    struct led_Status *led_Status = malloc(sizeof(struct led_Status));
    struct DHT11_Status *DHT11_Status = malloc(sizeof(struct DHT11_Status));
    if (led_Status == NULL || DHT11_Status == NULL)
    {
        free(led_Status);
        free(DHT11_Status);
        printf("malloc error: device package init failed\n");
        exit(1);
    }
    led_Status->led_status = LED_OFF;
    DHT11_Status->DHT11_status = DHT11_OFF;
    check_num(dev_package_num + 2);
    dev_package_msg[dev_package_num].index = dev_package_num;
    dev_package_msg[dev_package_num++].dev_Status = led_Status;
    dev_package_msg[dev_package_num].index = dev_package_num;
    dev_package_msg[dev_package_num++].dev_Status = DHT11_Status;
}

/* 释放初始化时动态分配的外设状态对象 */
void dev_package_destory()
{
    for (int i = 0; i < dev_package_num; i++)
    {
        free(dev_package_msg[i].dev_Status);
    }
}

/* LED / DHT11 这类开关量命令的统一出口。成功时一次发两条:
 *   (1) 状态消息 {"<键名>":<值>}      -> 界面立刻反映新状态
 *   (2) 命令结果 {ORDER ID,STATUS,MSG} -> 界面知道这条命令成了
 * 缓冲区放在函数内部,调用方不用传,避免 sizeof(指针) 只拿到 8 的坑 */
void action_send( long long order_id,char *s1_name, char *s1_bool, char *s2_bool, char *s2_msg)
{
    long long now = (long long)time(NULL);
    char msg_buf[256];
    char reply_buf[256];
    snprintf(msg_buf, sizeof(msg_buf), "{\"%s\":%s,\"TIME\":%lld}", s1_name, s1_bool, now);
    snprintf(reply_buf, sizeof(reply_buf), "{\"ORDER ID\":\"%06lld\",\"STATUS\":%s,\"MSG\":\"%s\",\"TIME\":%lld}", order_id, s2_bool, s2_msg, now);
    send_msg(DEV_SEND_TYPE_STATUS_MSG, strlen(msg_buf), msg_buf);
    send_msg(DEV_SEND_TYPE_ORDER_REPLY, strlen(reply_buf), reply_buf);
}

/* 执行 LED 开启指令并回传状态与命令回执 */
void led_on_action(long long order_id)
{
    ((struct led_Status *)(dev_package_msg[0].dev_Status))->led_status = LED_ON;
    gpio_led_on();
    action_send(order_id,"LED", "true", "true", "LED ON IS OK");
}

/* 执行 LED 关闭指令并回传状态与命令回执 */
void led_off_action(long long order_id)
{
    ((struct led_Status *)(dev_package_msg[0].dev_Status))->led_status = LED_OFF;
    gpio_led_off();
    action_send(order_id, "LED", "false", "true", "LED OFF IS OK");
}

/* 开启 DHT11 采集功能开关；若传感器在线则立刻采样上报一次 */
void DHT11_on_action( long long order_id)
{
    ((struct DHT11_Status *)(dev_package_msg[1].dev_Status))->DHT11_status = DHT11_ON;
    char msg_buf[256];
    int t = 0, h = 0;
    long long now = (long long)time(NULL);

    if (DHT11_online_flag && read_dht11(&t, &h))
    {
        now = (long long)time(NULL);
        snprintf(msg_buf, sizeof(msg_buf),
                 "{\"DHT11\":true,\"DHT11_ONLINE\":true,\"TEMP\":%d,\"HUM\":%d,\"TIME\":%lld}", t, h, now);
    }
    else
    {
        snprintf(msg_buf, sizeof(msg_buf),
                 "{\"DHT11\":true,\"DHT11_ONLINE\":%s,\"TEMP\":null,\"HUM\":null,\"TIME\":%lld}",
                 DHT11_online_flag ? "true" : "false", now);
    }
    send_msg( DEV_SEND_TYPE_STATUS_MSG, strlen(msg_buf), msg_buf);
    snprintf(msg_buf, sizeof(msg_buf), "{\"ORDER ID\":\"%06lld\",\"STATUS\":true,\"MSG\":\"DHT11 ON IS OK\",\"TIME\":%lld}", order_id, now);
    send_msg( DEV_SEND_TYPE_ORDER_REPLY, strlen(msg_buf), msg_buf);
}

/* 关闭 DHT11 采集功能开关并上报 null 温湿度占位 */
void DHT11_off_action(long long order_id)
{
    ((struct DHT11_Status *)(dev_package_msg[1].dev_Status))->DHT11_status = DHT11_OFF;
    char msg_buf[256];
    long long now = (long long)time(NULL);
    snprintf(msg_buf, sizeof(msg_buf),
             "{\"DHT11\":false,\"DHT11_ONLINE\":%s,\"TEMP\":null,\"HUM\":null,\"TIME\":%lld}",
             DHT11_online_flag ? "true" : "false", now);
    send_msg(DEV_SEND_TYPE_STATUS_MSG, strlen(msg_buf), msg_buf);
    snprintf(msg_buf, sizeof(msg_buf), "{\"ORDER ID\":\"%06lld\",\"STATUS\":true,\"MSG\":\"DHT11 OFF IS OK\",\"TIME\":%lld}", order_id, now);
    send_msg(DEV_SEND_TYPE_ORDER_REPLY, strlen(msg_buf), msg_buf);
}


/* 主动采样一次 DHT11 并发送状态消息与命令执行回执 */
int DHT11_CHECK_ACTION(long long order_id)
{
    char msg_buf[256];
    int t = 0, h = 0;
    long long now = (long long)time(NULL);

    if (!DHT11_online_flag)
    {
        printf("DHT11 ISNOT ONLINE, temp/hum set null\n");
        snprintf(msg_buf, sizeof(msg_buf), "{\"TEMP\":null,\"HUM\":null,\"DHT11\":true,\"DHT11_ONLINE\":false,\"TIME\":%lld}", now);
        send_msg(DEV_SEND_TYPE_STATUS_MSG, strlen(msg_buf), msg_buf);
        snprintf(msg_buf, sizeof(msg_buf), "{\"ORDER ID\":\"%06lld\",\"STATUS\":false,\"MSG\":\"DHT11 ISNOT ONLINE\",\"TIME\":%lld}", order_id, now);
        send_msg(DEV_SEND_TYPE_ORDER_REPLY, strlen(msg_buf), msg_buf);
        return 0;
    }


    if (read_dht11(&t, &h))
    {
        now = (long long)time(NULL);
        printf("CHECK IMX6ULL TEMP AND HUM: %d'C,%d%%\n", t, h);
        snprintf(msg_buf, sizeof(msg_buf), "{\"TEMP\":%d,\"HUM\":%d,\"DHT11\":true,\"DHT11_ONLINE\":true,\"TIME\":%lld}", t, h, now);
        send_msg( DEV_SEND_TYPE_STATUS_MSG, strlen(msg_buf), msg_buf);
        snprintf(msg_buf, sizeof(msg_buf), "{\"ORDER ID\":\"%06lld\",\"STATUS\":true,\"MSG\":\"DHT11 CHECK IS OK\",\"TIME\":%lld}", order_id, now);
        send_msg( DEV_SEND_TYPE_ORDER_REPLY, strlen(msg_buf), msg_buf);
        return 1;
    }
    now = (long long)time(NULL);
    printf("read_dht11 return error\n");
    snprintf(msg_buf, sizeof(msg_buf), "{\"ORDER ID\":\"%06lld\",\"STATUS\":false,\"MSG\":\"DHT11 CHECK ERROR: read_dht11 return error\",\"TIME\":%lld}", order_id, now);
    send_msg(DEV_SEND_TYPE_ORDER_REPLY, strlen(msg_buf), msg_buf);
    return 0;
}

/* 将耗时的 DHT11 在线检测 + 采样任务异步投递给线程池，避免阻塞命令接收线程 */
void DHT11_CHECK_INIT(long long order_id)
{
    struct pool_DHT11*temp=malloc(sizeof(struct pool_DHT11));
    temp->order_id =order_id;
    task_add(thread_pool,DHT11_CHECK_START,(void*)temp);
}

/* 线程池工作任务：先执行 10 秒滑动窗口在线检测，通过后再读取温湿度 */
void DHT11_CHECK_START(void *arg)
{
    struct pool_DHT11* temp=(struct pool_DHT11*)arg;
    long long order_id = temp->order_id;
    char msg_buf[256];
    dht11_online_check();
    if (!DHT11_online_flag||((struct DHT11_Status *)(dev_package_msg[1].dev_Status))->DHT11_status == DHT11_OFF)
    {
        long long now = (long long)time(NULL);
        snprintf(msg_buf, sizeof(msg_buf), "{\"TEMP\":null,\"HUM\":null,\"DHT11\":%s,\"DHT11_ONLINE\":%s,\"TIME\":%lld}",((struct DHT11_Status *)(dev_package_msg[1].dev_Status))->DHT11_status == DHT11_OFF?"false":"true",DHT11_online_flag?"true":"false", now);
        send_msg( DEV_SEND_TYPE_STATUS_MSG, strlen(msg_buf), msg_buf);
        if(!DHT11_online_flag&&((struct DHT11_Status *)(dev_package_msg[1].dev_Status))->DHT11_status == DHT11_OFF)
         snprintf(msg_buf, sizeof(msg_buf), "{\"ORDER ID\":\"%06lld\",\"STATUS\":false,\"MSG\":\"DHT11 ISNOT ONLINE,DHT11 IS OFF\",\"TIME\":%lld}", order_id, now);
        else
          snprintf(msg_buf, sizeof(msg_buf), "{\"ORDER ID\":\"%06lld\",\"STATUS\":false,\"MSG\":\"%s\",\"TIME\":%lld}", order_id,DHT11_online_flag?"DHT11 IS OFF":"DHT11 ISNOT ONLINE", now);
        send_msg( DEV_SEND_TYPE_ORDER_REPLY, strlen(msg_buf), msg_buf);
        free(temp);
        return;
    }
    DHT11_CHECK_ACTION(order_id);
    free(temp);
}

/* 将串口 fd 按升序插入监听数组，供 select 构造 maxfd */
int insert(int *wrfd, int infd)
{
    if (WR_COUNT == WRFD_SIZE)
    {
        return -1;
    }
    int *move = wrfd;
    int pos = 0;
    while (1)
    {
        if ((*move) == 0)
        {
            *(move) = infd;
            WR_COUNT++;
            break;
        }
        else if (*move < infd)
        {
            move += 1;
            pos++;
        }
        else
        {
            memmove(move + 1, move, (WR_COUNT - pos) * sizeof(int));
            *move = infd;
            WR_COUNT++;
            break;
        }
    }
    return 0;
}

/* 初始化 select 超时结构体与可读文件描述符集合 */
void select_prepare(int *wrfd, int timeout_ms)
{

    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;

    FD_ZERO(&rfds);
    int *move = wrfd;
    while ((*move) != 0)
    {
        FD_SET(*move, &rfds);
        move += 1;
    }
}

/* 阻塞等待串口可读事件，自动重试 EINTR 信号中断 */
int select_apply()
{
    int ret;
    do
    {
        ret = select(WRContainer[WR_COUNT - 1] + 1, &rfds, NULL, NULL, &tv);
    } while (ret < 0 && errno == EINTR);
    return (ret > 0) ? 1 : (ret == 0 ? 0 : -1);
}

/* 配置 RS485 串口为原始模式（Raw Mode）、8N1、无硬件/软件流控 */
int uart_config(int fd, speed_t baud)
{
    struct termios tio;
    if (tcgetattr(fd, &tio) < 0)
    {
        perror("tcgetattr error ");
        return 0;
    }
    cfmakeraw(&tio);
    cfsetispeed(&tio, baud);
    cfsetospeed(&tio, baud);
    tio.c_cflag |= (CLOCAL | CREAD);
    tio.c_cflag &= ~(PARENB | CSTOPB | CSIZE);
    tio.c_cflag |= CS8;
    tio.c_cflag &= ~CRTSCTS;

    tio.c_iflag &= ~(IXON | IXOFF | IXANY);

    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;
    if (tcsetattr(fd, TCSAFLUSH, &tio) < 0)
    {
        perror("tcsetattr error ");
        close(fd);
        return 0;
    }
    return 1;
}

/* 循环发送完整的 Modbus RTU 请求帧 */
int write_modbus(uint8_t *order, int size_num, int fd)
{
    int count_write = 0;
    while (count_write < size_num)
    {
        int ret = write(fd, order + count_write, size_num - count_write);
        if (ret <= 0)
        {
            perror("write_all perror");
            return 0;
        }
        count_write += ret;
    }
    return count_write;
}

/* 基于 select 的两段超时串口读取：首字节等 first_ms，后续帧间静默 idle_ms 判定收帧结束 */
int read_modbus(uint8_t *reply, int len, int fd, int first_ms, int idle_ms)
{
    int total = 0;
    int time_out = first_ms;
    while (total < len)
    {
        select_prepare(WRContainer, time_out);
        int temp = select_apply();
        if (temp <= 0)
        {
            break;
        }
        int ret = read(fd, reply + total, len - total);
        if (ret < 0)
        {
            perror("read error");
            return 0;
        }
        else if (ret == 0)
        {
            printf("peer closed the connection\n");
            return 0;
        }
        total += ret;
        time_out = idle_ms;
    }
    return total;
}

/* Modbus 继电器执行失败时的统一错误回执发送与串口关闭 */
void Relay_order_error_send(long long order_id, int FAIL_TYPE, int fd, char *error_buf)
{
    char msg_buf[2048];
    long long now = (long long)time(NULL);
    snprintf(msg_buf, sizeof(msg_buf), "{\"ORDER ID\":\"%06lld\",\"STATUS\":false,\"MSG\":\"%s\",\"TIME\":%lld}", order_id, error_buf, now);
    send_msg(FAIL_TYPE, strlen(msg_buf), msg_buf);
    printf("%s\n", error_buf);
    close(fd);
}


/*
 * 执行 Modbus RTU 继电器帧收发、CRC16 与异常码校验，并同步更新本地状态缓存：
 * - relay_table_sequence == 0      : FC01 读取 8 路物理状态（命令查询与周期上报共用）
 * - relay_table_sequence == SINGLE : FC05 控制单路继电器开关
 * - relay_table_sequence == 1 / 2  : FC0F 全部开启 / 全部关闭
 */
void Relay_order_run(long long order_id, uint8_t *para, int para_size, int *relay_table_sequence)
{
    WR_COUNT = 0;
    uint8_t *order = para;
    uint8_t reply[1024];
    int OK_TYPE = (order_id == REPORT_ORDER_FLAG) ? DEV_SEND_TYPE_REPORT : DEV_SEND_TYPE_STATUS_MSG;
    int FAIL_TYPE = (order_id == REPORT_ORDER_FLAG) ? DEV_SEND_TYPE_REPORT : DEV_SEND_TYPE_ORDER_REPLY;
    int fd = open("/dev/ttyUSB0", O_RDWR | O_NOCTTY);
    if (fd < 0)
    {
        Relay_order_error_send(order_id, FAIL_TYPE, fd, "open ttyusb error");
        return;
    }
    memset(WRContainer, 0, sizeof(WRContainer));
    int baud_set = 9600;
    if (!uart_config(fd, baud_set))
    {
        Relay_order_error_send(order_id, FAIL_TYPE, fd, "uart_config error");
        return;
    }
    if (insert(WRContainer, fd) == -1)
    {
        Relay_order_error_send(order_id, FAIL_TYPE, fd, "insert error");
        return;
    }
    int read_return = 0;
    if (write_modbus(order, para_size, fd) == 0)
    {
        Relay_order_error_send(order_id, FAIL_TYPE, fd, "write_Relay error");
        return;
    }
    if ((read_return = read_modbus(reply, sizeof(reply) / sizeof(uint8_t), fd, 300, 30)) == 0)
    {
        Relay_order_error_send(order_id, FAIL_TYPE, fd, "read_Relay error");
        return;
    }
    if (read_return < 5)
    {
        Relay_order_error_send(order_id, FAIL_TYPE, fd, "short reply");
        return;
    }
    if (crc16_modbus(reply, read_return) != 0)
    {
        Relay_order_error_send(order_id, FAIL_TYPE, fd, "crc error");
        return;
    }
    
    if (reply[1] & 0x80)
    {

        char what[64];
        snprintf(what, sizeof(what), "modbus exception 0x%02X", reply[2]);
        Relay_order_error_send(order_id, FAIL_TYPE, fd, what);
        return;
    }

    if (relay_table_sequence != NULL && (*relay_table_sequence) == 0)
    {
        char *reply_return = relay_look(reply[3], &order_id);
        char msg_buf[256];
        long long now = (long long)time(NULL);
        if (reply_return == NULL)
        {
            close(fd);
            return;
        }
        if (send_msg(OK_TYPE, strlen(reply_return), reply_return) < 0)
        {
            if (OK_TYPE == DEV_SEND_TYPE_REPORT)
                write_to_storage(reply_return, OK_TYPE);
        }
        if(order_id<0)
        snprintf(msg_buf, sizeof(msg_buf), "{\"ORDER ID\":\"%06lld\",\"STATUS\":true,\"MSG\":\"RELAY CHECK OK(REPORT)\",\"TIME\":%lld}", order_id, now);
        else
        snprintf(msg_buf, sizeof(msg_buf), "{\"ORDER ID\":\"%06lld\",\"STATUS\":true,\"MSG\":\"RELAY CHECK OK\",\"TIME\":%lld}", order_id, now);
        send_msg(DEV_SEND_TYPE_ORDER_REPLY, strlen(msg_buf), msg_buf);
        free(reply_return);
        close(fd);
        return;
    }

    else if (relay_table_sequence != NULL && (*relay_table_sequence) == SINGLE)
    {
        char reply_return[256];
        char msg_buf[256];
        long long now = (long long)time(NULL);
        memset(reply_return, 0, sizeof(reply_return));
        if (para[4] == 0xFF)
        {
            pthread_mutex_lock(&RELAY_MUTEX);
            relay_status_Storage[para[3] * 2 + 1] = '1';
            snprintf(reply_return, sizeof(reply_return), "{\"relay\":%s,\"TIME\":%lld}", relay_status_Storage, now);
            pthread_mutex_unlock(&RELAY_MUTEX);
        }
        else if (para[4] == 0x00)
        {
            pthread_mutex_lock(&RELAY_MUTEX);
            relay_status_Storage[para[3] * 2 + 1] = '0';
            snprintf(reply_return, sizeof(reply_return), "{\"relay\":%s,\"TIME\":%lld}", relay_status_Storage, now);
            pthread_mutex_unlock(&RELAY_MUTEX);
        }
        send_msg(DEV_SEND_TYPE_STATUS_MSG, strlen(reply_return), reply_return);
        snprintf(msg_buf, sizeof(msg_buf), "{\"ORDER ID\":\"%06lld\",\"STATUS\":true,\"MSG\":\"RELAY SIGNAL IS OK\",\"TIME\":%lld}", order_id, now);
        send_msg(DEV_SEND_TYPE_ORDER_REPLY, strlen(msg_buf), msg_buf);
        close(fd);
        return;
    }
    else if (relay_table_sequence != NULL && (*relay_table_sequence) == 1)
    {
        char reply_return[256];
        char msg_buf[256];
        long long now = (long long)time(NULL);
        pthread_mutex_lock(&RELAY_MUTEX);
        strcpy(relay_status_Storage, "[1,1,1,1,1,1,1,1]");
        snprintf(reply_return, sizeof(reply_return), "{\"relay\":%s,\"TIME\":%lld}", relay_status_Storage, now);
        pthread_mutex_unlock(&RELAY_MUTEX);
        send_msg(DEV_SEND_TYPE_STATUS_MSG, strlen(reply_return), reply_return);
        snprintf(msg_buf, sizeof(msg_buf), "{\"ORDER ID\":\"%06lld\",\"STATUS\":true,\"MSG\":\"RELAY ALL ON OK\",\"TIME\":%lld}", order_id, now);
        send_msg(DEV_SEND_TYPE_ORDER_REPLY, strlen(msg_buf), msg_buf);
        close(fd);
        return;
    }
    else if (relay_table_sequence != NULL && (*relay_table_sequence) == 2)
    {
        char reply_return[256];
        char msg_buf[256];
        long long now = (long long)time(NULL);
        pthread_mutex_lock(&RELAY_MUTEX);
        strcpy(relay_status_Storage, "[0,0,0,0,0,0,0,0]");
        snprintf(reply_return, sizeof(reply_return), "{\"relay\":%s,\"TIME\":%lld}", relay_status_Storage, now);
        pthread_mutex_unlock(&RELAY_MUTEX);
        send_msg(DEV_SEND_TYPE_STATUS_MSG, strlen(reply_return), reply_return);
        snprintf(msg_buf, sizeof(msg_buf), "{\"ORDER ID\":\"%06lld\",\"STATUS\":true,\"MSG\":\"RELAY ALL OFF OK\",\"TIME\":%lld}", order_id, now);
        send_msg(DEV_SEND_TYPE_ORDER_REPLY, strlen(msg_buf), msg_buf);
        close(fd);
        return;
    }
    close(fd);
    return;
}

/* 直接返回内存中的继电器状态缓存，不触发串口 Modbus 通信 */
void relay_cache_check(long long order_id)
{
    char msg_buf[256];
    long long now = (long long)time(NULL);
    pthread_mutex_lock(&RELAY_MUTEX);
    snprintf(msg_buf, sizeof(msg_buf), "{\"relay\":%s,\"TIME\":%lld}", relay_status_Storage, now);
    pthread_mutex_unlock(&RELAY_MUTEX);
    send_msg(DEV_SEND_TYPE_STATUS_MSG, strlen(msg_buf), msg_buf);
}


/* 云端指令总路由：依次匹配固定命令表、单路 RELAY1~8 动态指令、预设 Modbus 指令表 */
void handle_cloud_order(char *recv_buf, long long order_id)
{
    int command_num = command_list_num;
    int relay_num = relay_cmd_num;
    char msg_buf[256];
    for (int i = 0; i < command_num; i++)
    {
        if (strcmp(command_list[i].cmd_name, recv_buf) == 0)
        {
            command_list[i].cmd_func(order_id);
            return;
        }
    }

    int ch = 0;
    char act[16] = {0};
    if (sscanf(recv_buf, "RELAY%d %15s", &ch, act) == 2 && ch >= 1 && ch <= 8)
    {
        uint8_t frame[8] = {0x01, 0x05, 0x00, (uint8_t)(ch - 1), 0, 0};

        if (strcmp(act, "ON") == 0)
            frame[4] = 0xFF;
        else if (strcmp(act, "OFF") == 0)
            frame[4] = 0x00;

        int len = 6;
        CRC_MATH(frame, &len);
        pthread_mutex_lock(&RELAY_BUS_MUTEX);
        Relay_order_run(order_id, frame, len, &SINGLE);
        pthread_mutex_unlock(&RELAY_BUS_MUTEX);
        return;
    }
    for (int i = 0; i < relay_num; i++)
    {
        if (strcmp(relay_table[i].name, recv_buf) == 0)
        {
            pthread_mutex_lock(&RELAY_BUS_MUTEX);
            Relay_order_run( order_id, relay_table[i].frame, relay_table[i].len, &i);
            pthread_mutex_unlock(&RELAY_BUS_MUTEX);
            return;
        }
    }
    snprintf(msg_buf, sizeof(msg_buf), "{\"ORDER ID\":\"%06lld\",\"STATUS\":false,\"MSG\":\"unknown command\",\"TIME\":%lld}", order_id, (long long)time(NULL));
    send_msg(DEV_SEND_TYPE_ORDER_REPLY, strlen(msg_buf), msg_buf);
}
