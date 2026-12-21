/*
 * 文件名: server_cloud_order_run.c
 * 说明:   中转服务端下行 TCP 发送实现：封装 [server_id 4B][type 1B][len 4B][payload] 并回执发送失败
 */
#include "server_cloud_order_run.h"

/* 循环写满指定字节数，防止 TCP 单次 write 部分发送 */
int write_full(int fd,char *buf,int len)
{
    int total=0;
    while(total<len)
    {
        int ret=write(fd,buf+total,len-total);
        if(ret<=0)
        {
            printf("write error\n");
            return -1;
        }
        total+=ret;
    }
    return total;
}


/* 写设备失败时的统一回执：和设备执行回执同一套 schema，云端能直接解析 */
static void reply_write_error(int dev_send_id)
{
    char publish_buf[1024];
    char error_buf[128];
    snprintf(publish_buf, sizeof(publish_buf),
             CLOUD_RECV_DEV_REPLY_ERROR_TOPIC"%d", dev_send_id);
    snprintf(error_buf, sizeof(error_buf),
             "{\"SRC\":\"server\",\"STATUS\":false,\"MSG\":\"write to device failed\"}");
    mosquitto_publish(mosq, NULL, publish_buf, strlen(error_buf), error_buf, 0, false);
}

/* 按自定义帧协议封装指令并发送到设备 TCP 连接，任一阶段写失败均向 MQTT 回传错误回执 */
void send_order_msg(int dev_send_id,int dev_send_fd,char type,int data_len,char *data)
{
    int server_id=SERVER_ID;
    int ret;
    server_id=htonl(server_id);
    ret=write_full(dev_send_fd,(char*)&server_id,4);
    if(ret<0)
    {
        reply_write_error(dev_send_id);
        return ;
    }
    ret=write_full(dev_send_fd,&type,1);
    if(ret<0)
    {
        reply_write_error(dev_send_id);
        return ;
    }
    int data_len_c=htonl(data_len);
    ret=write_full(dev_send_fd,(char*)&data_len_c,4);
    if(ret<0)
    {
        reply_write_error(dev_send_id);
        return ;
    }
    ret=write_full(dev_send_fd,data,data_len);
    if(ret<0)
    {
        reply_write_error(dev_send_id);
        return ;
    }
}
