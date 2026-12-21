/*
 * 文件名: device_real_order_init.c
 * 说明:   设备端命令分发表、Modbus RTU 预设指令表、CRC16 校验计算与继电器位图解析
 */
#include "device_real_headfile.h"   
#include "thread_pool.h"                                          

/* 逐位解析继电器状态并更新全局缓存字符串 relay_status_Storage 的辅助宏 */
#define RELAY_MATCH\
    {\
        pthread_mutex_lock(&RELAY_MUTEX);\
        relay_status_Storage[1+2*r_count]='1';\
        pthread_mutex_unlock(&RELAY_MUTEX);\
        r_count++;       \
    }                    \
    else \
    {\
        pthread_mutex_lock(&RELAY_MUTEX);\
        relay_status_Storage[1+2*r_count]='0';\
        pthread_mutex_unlock(&RELAY_MUTEX);\
        r_count++;\
    }


char relay_status_Storage[64] ="[0,0,0,0,0,0,0,0]";
const int relay_Storage_size =64;

/* 字符串命令到处理函数的静态映射表 */
struct command command_list[] =
    {
        {"LED ON", led_on_action},
        {"LED OFF", led_off_action},
        {"DHT11 ON", DHT11_on_action},
        {"DHT11 OFF", DHT11_off_action},
        {"DHT11 CHECK", DHT11_CHECK_INIT},
        {"Relay CACHE CHECK", relay_cache_check}};
const int command_list_num = sizeof(command_list) / sizeof(command_list[0]);

/* 预设 Modbus RTU 指令表（初始化时自动追加 2 字节 CRC16 校验码） */
struct relay_cmd relay_table[] =
    {
        {"Relay PHYSICAL CHECK", {0x01, 0x01, 0x00, 0x00, 0x00, 0x08}, 6},
        {"Relay ALL ON", {0x01, 0x0F, 0x00, 0x00, 0x00, 0x08, 0x01, 0xFF}, 8},
        {"Relay ALL OFF", {0x01, 0x0F, 0x00, 0x00, 0x00, 0x08, 0x01, 0x00}, 8},
};

/* 标准 Modbus RTU CRC16 校验计算（多项式 0xA001，初值 0xFFFF） */
uint16_t crc16_modbus(const uint8_t *buf, int len)
{
    uint16_t crc = 0xFFFF;
    for (int i = 0; i < len; i++)
    {
        crc ^= buf[i];
        for (int j = 0; j < 8; j++)
            crc = (crc & 1) ? ((crc >> 1) ^ 0xA001) : (crc >> 1);
    }
    return crc;
}

/* 计算 CRC16 并以小端顺序追加到 Modbus 帧末尾，同时将帧长 +2 */
void CRC_MATH(uint8_t *buf, int *real_len)
{
    int len = *real_len;
    uint16_t crc = crc16_modbus(buf, len);
    (*real_len) += 2;
    buf[len] = crc & 0xFF;
    buf[len + 1] = crc >> 8;
}
/* 把 Modbus 读回来的 8 位位图转成 JSON 片段,同时刷新缓存。
 * 返回 malloc 出来的字符串,调用者负责 free;失败返回 NULL。
 * 分三种情况:全 0 / 全 1 直接写常量,中间态走 RELAY_MATCH 逐位写 */
char *relay_look(uint16_t look, long long int *order_id)
{
    int relay_msg_size = 1024;
    char *relay_msg = (char *)malloc(relay_msg_size);
    if (relay_msg == NULL)
    {
        printf("malloc relay_msg error\n");
        return NULL;
    }
    memset(relay_msg, 0, 1024);
    long long now = (long long)time(NULL);
    if ((look & 0xFF) == 0)
    {
        snprintf(relay_msg, relay_msg_size, "{\"relay\":[0,0,0,0,0,0,0,0],\"TIME\":%lld}", now);
        pthread_mutex_lock(&RELAY_MUTEX);
        strcpy(relay_status_Storage,"[0,0,0,0,0,0,0,0]");
        pthread_mutex_unlock(&RELAY_MUTEX);
    }
    else if ((look & 0xFF) == 0xFF)
    {
        snprintf(relay_msg, relay_msg_size, "{\"relay\":[1,1,1,1,1,1,1,1],\"TIME\":%lld}", now);
        pthread_mutex_lock(&RELAY_MUTEX);
        strcpy(relay_status_Storage,"[1,1,1,1,1,1,1,1]");
        pthread_mutex_unlock(&RELAY_MUTEX);
    }
    else
    {
        int r_count = 0;
        if ((look & 0x01) == 0x01)
            RELAY_MATCH
        if ((look & 0x02) == 0x02)
            RELAY_MATCH
        if ((look & 0x04) == 0x04)
            RELAY_MATCH
        if ((look & 0x08) == 0x08)
            RELAY_MATCH
        if ((look & 0x10) == 0x10)
            RELAY_MATCH
        if ((look & 0x20) == 0x20)
            RELAY_MATCH
        if ((look & 0x40) == 0x40)
            RELAY_MATCH
        if ((look & 0x80) == 0x80)
            RELAY_MATCH
        pthread_mutex_lock(&RELAY_MUTEX);
        
        snprintf(relay_msg, relay_msg_size, "{\"relay\":%s,\"TIME\":%lld}", relay_status_Storage, now);
        pthread_mutex_unlock(&RELAY_MUTEX);
    }
    return relay_msg;
}

const int relay_cmd_num = sizeof(relay_table) / sizeof(relay_table[0]);
