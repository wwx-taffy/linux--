#ifndef __SERVER_CLOUDE_ORDER_RUN_H__
#define __SERVER_CLOUDE_ORDER_RUN_H__

#include "server_function.h"

void send_order_msg(int dev_send_id,int dev_send_fd,char type,int data_len,char *data);
#endif