/*
 * 文件名: modbus-test.c
 * 说明:   RS485 Modbus RTU 独立串口测试程序（使用 FC01 查询 8 路继电器状态）
 */
#include "modbusheadfile.h"
#define WRFD_SIZE 1024
int WRContainer[WRFD_SIZE+1];
int WR_COUNT=0;
struct timeval tv;
fd_set rfds;

/* 将文件描述符按升序插入监听数组，方便 select 快速取 maxfd */
int insert(int *wrfd,int infd)
{
    if(WR_COUNT==WRFD_SIZE)
    {
        return -1;
    }
    int *move=wrfd;
    int pos=0;
    while (1)
    {
        if((*move)==0)
        {
            *(move)=infd;
            WR_COUNT++;
            break;
        }
        else if(*move<infd)
        {
            move+=1;
            pos++;
        }
        else
        {
            memmove(move+1,move,(WR_COUNT-pos)*sizeof(int));
            *move=infd;
            WR_COUNT++;
            break;
        }
    }
    return 0;
}

/* 填充 select 超时时间与读集合 rfds */
void select_prepare(int *wrfd,int timeout_ms)
{

    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;

    FD_ZERO(&rfds);
    int *move = wrfd;
    while ((*move) != 0)
    {
        FD_SET(*move, &rfds);
        move+=1;
    }
}


/* 执行 select 等待可读事件，自动处理 EINTR 信号中断 */
int select_apply()
{
    int ret;
    do
    {
        ret = select(WRContainer[WR_COUNT-1]+1, &rfds, NULL, NULL, &tv);
    } while (ret < 0 && errno == EINTR);
    return (ret > 0) ? 1 : (ret == 0 ? 0 : -1);
}



/* 配置串口为原始模式（Raw Mode）、8N1、无流控 */
int uart_config(int fd, speed_t baud)
{
    struct termios tio;
    if (tcgetattr(fd, &tio) < 0)
    {
        perror("tcgetattr error NO1");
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
        perror("tcsetattr error NO2");
        close(fd);
        return 0;
    }
    return 1;
}


/* 循环写满指定长度的 Modbus RTU 请求帧 */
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

/* 基于 select 的两段超时串口读取：首字节等待 first_ms，帧间静默 idle_ms 判帧结束 */
int read_modbus(uint8_t *reply, int len, int fd,int first_ms,int idle_ms)
{
    int total = 0;
    int time_out=first_ms;
    while (total < len)
    {
        select_prepare(WRContainer,time_out);
        int temp=select_apply();
        if(temp<=0)
        {
            break;;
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
        time_out=idle_ms;
    }
    return total;
}

int main(void)
{
    int fd = open("/dev/ttyUSB0", O_RDWR | O_NOCTTY);
    if (fd < 0)
    {
        perror("open error");
        return -1;
    }
    memset(WRContainer,0,sizeof(WRContainer));
    int baud_set = 9600;
    if (!uart_config(fd, baud_set))
        return -1;
    if(insert(WRContainer,fd)==-1)
    {
        perror("insert error");
    }
    uint8_t order[8] = {0x01, 0x01, 0x00, 0x00, 0x00, 0x08, 0x3D, 0xCC};
    uint8_t reply[1024];
    int read_return=0;
    if(write_modbus(order, sizeof(order) / sizeof(uint8_t), fd)==0)
    {
        perror("write_all error");
        return -1;
    }
    if((read_return=read_modbus(reply, sizeof(reply) / sizeof(uint8_t), fd,300,30))==0)
    {
        perror("read_all error");
        return -1;
    }
    
    for(int i=0;i<read_return;i++)
    {
        printf("%02x   ", reply[i]);
        fflush(stdout);
    }
    return 0;
}