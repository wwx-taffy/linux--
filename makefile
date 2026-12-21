# 嵌入式 Linux 智能网关 Makefile（支持本机编译、ASan 内存检错与 ARM 交叉编译）
all:myheadfile.h \
	device_real_headfile.h thread_pool.h\
	server_cloud_order_run.h server_function.h\
    cloud.c \
	server.c  server_function.c   server_cloud_order_run.c \
	device_real_order_run.c  device_real_order_init.c device_real_share.c thread_pool.c\
	imx6ull_device.c  imx6ull_device_control.c    

	gcc -Wall -o imx6ull_device imx6ull_device.c  device_real_order_run.c  device_real_order_init.c device_real_share.c imx6ull_device_control.c thread_pool.c  -pthread -lcjson
	gcc -Wall -o server server.c server_function.c server_cloud_order_run.c -lmosquitto -pthread -lcjson
	gcc -Wall -o cloud cloud.c -lmosquitto -pthread -lcjson


memory:
	gcc -Wall -fsanitize=address -fno-omit-frame-pointer -g -o imx6ull_device imx6ull_device.c  device_real_order_run.c  device_real_order_init.c device_real_share.c imx6ull_device_control.c thread_pool.c -pthread -lcjson
	gcc -Wall -fsanitize=address -fno-omit-frame-pointer -g -o server server.c server_function.c server_cloud_order_run.c -lmosquitto -pthread -lcjson
	gcc -Wall -fsanitize=address -fno-omit-frame-pointer -g -o cloud cloud.c -lmosquitto -pthread  -lcjson



arm:
	arm-linux-gnueabihf-gcc -static -o imx6ull_device imx6ull_device.c device_real_order_run.c device_real_order_init.c device_real_share.c imx6ull_device_control.c thread_pool.c

imx6ull:
	scp imx6ull_device root@192.168.1.10:/root/

modbus-arm:
	arm-linux-gnueabihf-gcc -static -o modbus-test modbus-test.c
modbus:
	scp modbus-test root@192.168.1.10:/root/
clean:
	-rm -rf server
	-rm -rf heart.log
	-rm -rf cloud
	-rm -rf imx6ull_device