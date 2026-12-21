/*
 * 文件名: modbusheadfile.h
 * 说明:   RS485 / Modbus RTU 独立串口调试工具头文件
 */
#ifndef __MODBUSHEADFILE__
#define __MODBUSHEADFILE__
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <arpa/inet.h>
#include <errno.h>
#include <sys/socket.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <netinet/in.h>
#include <time.h>
#include <sys/epoll.h>
#include <mosquitto.h>
#include <sys/ioctl.h>
#include <sys/klog.h>
#include <sys/time.h>  
#include <termios.h> 
#define WRFD_SIZE 1024

int insert(int *wrfd,int infd);
void select_prepare(int *wrfd,int timeout_ms);
int select_apply();
int uart_config(int fd, speed_t baud);
int write_modbus(uint8_t *order, int size_num, int fd);
int read_modbus(uint8_t *reply, int len, int fd,int first_ms,int idle_ms);
extern int WRContainer[WRFD_SIZE+1];
extern int WR_COUNT;
extern struct timeval tv;
fd_set rfds;
#endif
