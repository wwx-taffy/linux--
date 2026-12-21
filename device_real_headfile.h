/*
 * 文件名: device_real_headfile.h
 * 说明:   设备端（i.MX6ULL）通信协议宏定义、外设数据结构与各模块接口声明汇总
 */
#ifndef __DEVICE_REAL_HEADFILE_H__
#define __DEVICE_REAL_HEADFILE_H__

/* ============================================================
 * 上行协议速查(设备 -> 服务端 -> 云端)
 * ------------------------------------------------------------
 * TCP 帧:  [dev_id 4B 网络序][type 1B][data_len 4B 网络序][data...]
 *
 * 设备只发 4 类,payload 除心跳外都是 JSON:
 *
 *  '0' 心跳     ->  "heart beat"            服务端只看连接是否活着
 *  '1' 状态     ->  msg/data/{id}
 *                  {"LED":true,"DHT11":true,"DHT11_ONLINE":true,"TEMP":25,"HUM":60}
 *                  {"relay":[1,0,1,0,0,0,0,0]}
 *                  命令成功后的**即时**状态,让界面立刻反映变化
 *  '2' 命令结果 ->  reply/data/{id}、reply/error/{id}
 *                  {"ORDER ID":"000001","STATUS":true,"MSG":"LED ON IS OK"}
 *                  {"ORDER ID":"000002","STATUS":false,"MSG":"modbus exception 0x04"}
 *                  每条命令**必回一条**,成功失败都回
 *  '3' 周期上报 ->  msg/report/{id}
 *                  每 60 秒一次,内容是状态快照 + 继电器实际位置(两条)
 *
 * 状态字段:
 *  "LED"           bool    软件记录的灯状态
 *  "DHT11"         bool    功能开关(用户点按钮设的),和硬件无关
 *  "DHT11_ONLINE"  bool    是否在线;为 false 时 TEMP/HUM **一律 null**
 *  "TEMP"/"HUM"    number  或 null;不在线 或 这次没读到 都是 null
 *  "relay"         [8]     每元素 0/1,下标 0 就是 CH1
 * ============================================================ */

#include "myheadfile.h"
#define DEV_SEND_TYPE_HEART '0'        /* 心跳,每 3 秒 */
#define DEV_SEND_TYPE_STATUS_MSG '1'   /* 状态快照,命令成功后立刻发 */
#define DEV_SEND_TYPE_ORDER_REPLY '2'  /* 命令结果,成功失败都发 */
#define DEV_SEND_TYPE_REPORT '3'       /* 周期上报,60 秒一次 */

/* 继电器那组命令和周期上报共用 Relay_order_run(),
 * 但上报不该回 ORDER_REPLY,所以用这个魔数当伪 order_id,
 * 函数内部据此把"命令结果"降级成"上报" */
#define REPORT_ORDER_FLAG -1


#define SERVER_SEND_TYPE_CLOUD_ORDER '0'




/* 注意极性反着:0 = 亮,1 = 灭(和 GPIO 电平一致,别看反) */
#define LED_ON 0
#define LED_OFF 1
#define LED_NEW_STATUS_YES 1
#define LED_NEW_STATUS_NO 0
/* 同样是反的:0 = 功能开,1 = 功能关 */
#define DHT11_ON 0
#define DHT11_OFF 1


/* 在线判据:一次检查内部完成 —— 先取基准条数,等 DHT11_ONLINE_WINDOW_SEC 秒,
 * 再取一次,两次相减就是这段时间新增的错误条数,超过阈值判离线。
 *
 * 实测(驱动采样周期固定 1.28 秒):
 *   传感器接好、温度正常  ->  约 11 条/分钟,10 秒内约 1.8 条
 *                            (会成串出现,5 秒里最多见过 3 条)
 *   传感器彻底不应答      ->  约 47 条/分钟,10 秒内 7~8 条(每次采样都失败)
 *
 * 阈值 6:正常基本到不了,坏了一定超过。
 * 窗口不能太短 —— 5 秒最多只采 4 次,阈值一旦超过 4 就永远触发不了 */
#define DHT11_ONLINE_WINDOW_SEC   10
#define DHT11_ONLINE_ERROR_LIMIT  6

#define DHT11_PIN 115
/* 给 DHT11_online_flag 用:1 = 在线,0 = 离线。
 * 这里的 OPEN 指"传感器能应答",不是"功能已开启",别和 DHT11_ON 混 */
#define DHT11_OPEN 1
#define DHT11_CLOSE 0


#define WRFD_SIZE 1024


struct command
{
    const char *cmd_name;
    void (*cmd_func)(long long order_id);
};

struct relay_cmd
{
    const char *name;
    uint8_t frame[128];
    int len;
};

struct dev_package_msg
{
    int index;
    void *dev_Status;
};

struct DHT11_Status
{
    int DHT11_status;
};

struct led_Status
{
    int led_status;
};


struct pool_DHT11
{
    long long order_id;
};

extern int socket_fd_source;

extern off_t offset_now;
extern off_t offset_pre;
void write_to_storage(char*msg_buf,char type);


extern pthread_mutex_t connect_mutex;
extern pthread_mutex_t RELAY_MUTEX;
extern pthread_mutex_t RELAY_BUS_MUTEX;
extern pthread_mutex_t STORAGE_FILE_MUTEX;
extern struct command command_list[];
extern struct relay_cmd relay_table[];
extern struct dev_package_msg dev_package_msg[1024];
extern const int command_list_num;
extern const int relay_cmd_num;
extern volatile int connect_flag;
extern int DEV_ID;
extern int dev_package_num;

void handle_cloud_order(char *recv_buf,long long order_id);

int send_msg(char type, int data_len, char *data);
int read_full(int fd, char *buf, int len);
int write_full(int fd, char *buf, int len);
void *heart_thread(void *arg);
void *report_thread(void *arg);
void *cmd_thread(void *arg);
void *online_send_thread(void *arg);

void check_num(int num);
void dev_package_init();
void led_on_action(long long order_id);
void led_off_action(long long order_id);
void DHT11_on_action(long long order_id);
void DHT11_off_action(long long order_id);
void DHT11_CHECK_INIT(long long order_id);
int DHT11_CHECK_ACTION(long long order_id);
void dev_package_destory();

void write_sys_value(const char *path, const char *value);
void gpio_init(const char *gpio_path, const char *gpio_dir, const char *name);
void gpio_destory(const char *name);
void gpio_led_off();
void gpio_led_on();

extern int DHT11_online_flag;
int dht11_driver_count_error(int *count);
void dht11_online_check(void);
int dht11_init();
int read_dht11(int *temp, int *hum);

int insert(int *wrfd, int infd);
void select_prepare(int *wrfd, int timeout_ms);
int select_apply();
int uart_config(int fd, speed_t baud);
int write_modbus(uint8_t *order, int size_num, int fd);
int read_modbus(uint8_t *reply, int len, int fd, int first_ms, int idle_ms);
void CRC_MATH(uint8_t *buf, int *real_len);
void relay_order_init();
void Relay_order_run(long long order_id, uint8_t *para, int para_size, int *relay_sequence);
void relay_cache_check(long long order_id);
void relay_state_sync();
char *relay_look(uint16_t look, long long int *order_id);
uint16_t crc16_modbus(const uint8_t *buf, int len);
extern const int relay_Storage_size;
extern char relay_status_Storage[64];
extern int WRContainer[WRFD_SIZE + 1];
extern int WR_COUNT;
extern struct timeval tv;
extern fd_set rfds;


//阻塞任务塞到线程池
void DHT11_CHECK_START(void *arg);

#endif