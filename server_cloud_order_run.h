/*
 * 文件名: server_cloud_order_run.h
 * 说明:   中转服务端下行封包发送模块头文件（将 MQTT 控制指令转发至设备端 TCP）
 */
#ifndef __SERVER_CLOUDE_ORDER_RUN_H__
#define __SERVER_CLOUDE_ORDER_RUN_H__

#include "server_function.h"

/* 封装 9 字节协议头并通过 TCP 下发指令给指定设备 */
void send_order_msg(int dev_send_id,int dev_send_fd,char type,int data_len,char *data);
#endif