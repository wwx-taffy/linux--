
/*
 * 文件名: imx6ull_device_control.c
 * 说明:   设备端底层外设交互封装
 *         - LED：通过 Linux sysfs GPIO 接口控制（gpio131，低电平点亮）
 *         - DHT11：通过字符设备 /dev/dht11 的 ioctl 初始化与读取，配合 klogctl 滑动窗口判在线
 *         - 继电器：开机通过 RS485 Modbus RTU (FC01) 同步 8 路物理状态到内存缓存
 */
#include "device_real_headfile.h"
static int dht11_fd = -1;

/* 向指定 sysfs 属性文件写入字符串值 */
void write_sys_value(const char *path, const char *value)
{
    FILE *fp = fopen(path, "w");
    if (fp == NULL)
    {
        printf("open %s error\n", path);
        return;
    }
    fputs(value, fp);
    fclose(fp);
}

/* 导出并初始化指定 GPIO 为输出方向，默认拉高（熄灭状态） */
void gpio_init(const char *gpio_path, const char *gpio_dir, const char *name)
{
    if (access(gpio_path, F_OK) != 0)
    {
        write_sys_value("/sys/class/gpio/export", name);
        sleep(1);
    }
    write_sys_value(gpio_dir, "out");
    char path[128];
    sprintf(path, "/sys/class/gpio/gpio%s/value", name);
    write_sys_value(path, "1");
}

/* 取消导出指定 sysfs GPIO */
void gpio_destory(const char *name)
{
    char path[128];
    sprintf(path, "/sys/class/gpio/gpio%s", name);
    if (access(path, F_OK) == 0)
    {
        write_sys_value("/sys/class/gpio/unexport", name);
    }
}

/* 关闭板载 LED（低电平有效，写 1 熄灭） */
void gpio_led_off()
{
    char path[128];
    sprintf(path, "/sys/class/gpio/gpio%d/value", 131);
    write_sys_value(path, "1");
}

/* 点亮板载 LED（低电平有效，写 0 点亮） */
void gpio_led_on()
{
    char path[128];
    sprintf(path, "/sys/class/gpio/gpio%d/value", 131);
    write_sys_value(path, "0");
}

/* 判断 DHT11 是否在线的土办法:去内核日志里数 "DHT11 response error" 的条数。
 * 驱动在传感器不应答时会往 dmesg 打这句,所以条数一直在涨就说明硬件有问题。
 * 单次条数没意义,要看一段时间内的**增量** —— 基准是 dht11_online_check()
 * 里的局部变量 base,不再依赖全局状态。
 * 返回 0 表示连日志都读不到(klogctl 失败) */
int dht11_driver_count_error(int *count)
{
    static char kbuf[32768];
    int len = klogctl(3, kbuf, (int)sizeof(kbuf) - 1);
    if (len <= 0)
    {
        perror("log error");
        return 0;
    }
    kbuf[len] = '\0';
    char *p = kbuf;
    int n = 0;
    while ((p = strstr(p, "DHT11 response error")) != NULL)
    {
        n++;
        p++;
    }
    *count = n;
    return 1;
}

/* 在线判据:一次调用内完成完整的测量流程。
 *
 *   ① 先数一次 -> 基准 base
 *   ② 等 DHT11_ONLINE_WINDOW_SEC 秒
 *   ③ 再数一次 -> now
 *   ④ delta = now - base,就是这段时间新增的错误条数
 *   ⑤ delta 超过阈值 -> 离线
 *
 * 为什么必须这样写(而不是"上次的条数存在静态变量里,下次调用再比"):
 *   那样等于用"两次调用的间隔"当测量窗口。间隔一变,同一个传感器
 *   的结论就跟着变 —— 那就不是测传感器,是测调用频率。
 *   放在一次调用里,sleep 多久由我们定,结论才是稳定的。
 *
 * 注意:本函数会阻塞 DHT11_ONLINE_WINDOW_SEC 秒。
 * 只由上报线程(60 秒周期)调用。命令路径 DHT11_ONLINE_LOOK 不能调它,
 * 否则每条命令都要等 10 秒。 */
void  dht11_online_check(void)
{
    if (dht11_fd < 0)
    {
       DHT11_online_flag=DHT11_CLOSE;
       return ;
    }                     /* 驱动/设备节点就没起来 */

    int base = 0;
    if (!dht11_driver_count_error(&base))
    {
       DHT11_online_flag=DHT11_CLOSE;
       return ;   
    }                   /* 日志都读不到 */

    sleep(DHT11_ONLINE_WINDOW_SEC);             /* ② 观察窗口 */

    int now = 0;
    if (!dht11_driver_count_error(&now))
    {
       DHT11_online_flag=DHT11_CLOSE;
       return ; 
    }

    int delta = (now >= base) ? (now - base) : 0;   /* 日志被 dmesg -c 清过就按 0 */

    DHT11_online_flag = (delta >= DHT11_ONLINE_ERROR_LIMIT)
                        ? DHT11_CLOSE : DHT11_OPEN;
    return;
}

/* 打开 /dev/dht11 字符设备并通过 ioctl 绑定引脚号，初始化后等待传感器稳定 */
int dht11_init()
{
    dht11_fd = open("/dev/dht11", O_RDWR);
    if (dht11_fd < 0)
    {
        perror("open /dev/dht11");
        dht11_fd = -1;
        return 0;
    }
    int ret;
    int pin = DHT11_PIN;
    ret = ioctl(dht11_fd, _IOW('d', 0, int), &pin);
    if (ret < 0)
    {
        perror("ioctl init");
        close(dht11_fd);
        dht11_fd = -1;
        return 0;
    }
    sleep(2);
    return 1;
}

/* 真正读硬件的那层,自带 3 秒节流:3 秒内重复调用直接返回上次结果。
 * 所以 60 秒的周期上报和用户点按钮不会叠加触发硬件操作。
 * 调用方必须走下面的 read_dht11() 外壳拿锁,不要直接调这个 */
static int read_dht11_locked(int *temp, int *hum)
{
    static time_t last_try = 0;
    time_t now_try = time(NULL);
    static int last_temp = 0;
    static int last_hum = 0;
    static int last_ok = 0;
    if (last_try!=0&&(now_try - last_try) < 3)
    {
        if (!last_ok)
            return 0;
        *temp = last_temp;
        *hum = last_hum;
        return 1;
    }
    last_try = now_try;
    if (dht11_fd < 0)
    {
        printf("dht11_fd error\n");
        last_ok = 0;
        return 0;
    }
    int ret = 0;
    int v = 0;
    ret = ioctl(dht11_fd, _IOWR('d', 2, int), &v);
    if (ret < 0)
    {
        perror("ioctl WR");
        last_ok = 0;
        return 0;
    }
    *temp = (v >> 8) & 0XFF;
    *hum = v & 0xFF;
    last_temp = *temp;
    last_hum = *hum;
    last_ok = 1;
    return 1;
}

/* report_thread 和 cmd_thread 现在都会调它,加锁串行化 ioctl */
int read_dht11(int *temp, int *hum)
{
    static pthread_mutex_t dht11_lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&dht11_lock);
    int ok = read_dht11_locked(temp, hum);
    pthread_mutex_unlock(&dht11_lock);
    return ok;
}

/* 开机时用 FC01 读一次继电器的真实位置,把缓存刷成硬件的样子。
 * 逐位取 reply[3],拼成 "[1,0,1,0,...]";最后一位单独处理以免多出尾逗号 */
void relay_state_sync()
{
    uint8_t frame[8] = {0x01, 0x01, 0x00, 0x00, 0x00, 0x08};
    uint8_t reply[16];
    int len = 6;
    CRC_MATH(frame, &len);

    int fd = open("/dev/ttyUSB0", O_RDWR | O_NOCTTY);
    if (fd < 0)
        return;
    if (!uart_config(fd, 9600))
    {
        close(fd);
        return;
    }

    WR_COUNT = 0;
    memset(WRContainer, 0, sizeof(WRContainer));
    if (insert(WRContainer, fd) == -1)
    {
        close(fd);
        return;
    }

    if (write_modbus(frame, len, fd) > 0)
    {
        int n = read_modbus(reply, sizeof(reply), fd, 300, 30);
        if (n == 6 && crc16_modbus(reply, n) == 0 &&
            reply[1] == 0x01 && reply[2] == 1)
        {
            int test[8]={1,1,1,1,1,1,1,1};
            for(int i=0;i<8;i++)
            {
                test[i]=test[i]&(reply[3]>>i);
            }
            pthread_mutex_lock(&RELAY_MUTEX);
            int offset =snprintf(relay_status_Storage,relay_Storage_size,"[");
            for(int i=0;i<8;i++)
            {
                if(i+1<8)
                offset +=snprintf(relay_status_Storage+offset,relay_Storage_size-offset,"%d,",test[i]);
                else
                offset +=snprintf(relay_status_Storage+offset,relay_Storage_size-offset,"%d",test[i]);
            }
            snprintf(relay_status_Storage+offset,relay_Storage_size-offset,"]");
            pthread_mutex_unlock(&RELAY_MUTEX);
            printf("relay state synced: 0x%02X\n", reply[3]);
        }
    }
    close(fd);
}

/* 初始化预设 Modbus 继电器指令表的 CRC16，并开机同步一次实际继电器状态 */
void relay_order_init()
{
    for (int i = 0; i < relay_cmd_num; i++)
    {
        CRC_MATH(relay_table[i].frame, &(relay_table[i].len));
    }
    relay_state_sync();
    memset(WRContainer, 0, sizeof(WRContainer));
}