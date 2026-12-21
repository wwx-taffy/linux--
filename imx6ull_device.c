#include "device_real_headfile.h"
#include "thread_pool.h"
#include <netinet/tcp.h>
#define CONNECT_IP "192.168.1.100"
pthread_mutex_t connect_mutex = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t RELAY_MUTEX = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t RELAY_BUS_MUTEX = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t STORAGE_FILE_MUTEX = PTHREAD_MUTEX_INITIALIZER;
int DEV_ID = 1003;
volatile int connect_flag = 0;
int socket_fd_source = -1;
pool *thread_pool;
off_t offset_now=0;
off_t offset_pre=0;


int main(int argc, char *argv[]) {

  int lock_fd = open("/tmp/imx6ull_device.lock", O_CREAT | O_RDWR, 0644);
  if (lock_fd < 0) {
    perror("open lock file");
    return 1;
  }
  if (flock(lock_fd, LOCK_EX | LOCK_NB) < 0) {
    printf("已有另一个 imx6ull_device 正在运行，退出！\n");
    close(lock_fd);
    return 1;
  }


  setvbuf(stdout, NULL, _IONBF, 0);
  system("hwclock -s");                  /* RTC 的时间 → 系统时间 */
  if(time(NULL) < 1577836800)
  printf("RTC 时间无效,等连上网关再校准\n");
  signal(SIGPIPE, SIG_IGN);
  srand(time(NULL));
  gpio_init("/sys/class/gpio/gpio131", "/sys/class/gpio/gpio131/direction",
            "131");
  if (!dht11_init())
    printf("WARNING: dht11 init failed, sensor disabled, gateway continues\n");
  dev_package_init();
  relay_order_init();
  thread_pool = pool_create(4);
  pthread_t heart_tid, report_tid, cmd_tid, online_send_tid;
  printf("开始创建线程\n");
  pthread_create(&report_tid, NULL, report_thread, NULL);
  printf("创建线程完成,开始连接\n");
  while (1) {
    int socket_temp = socket(AF_INET, SOCK_STREAM, 0);
    unsigned int timeout_ms = 10000; 
    setsockopt(socket_temp, IPPROTO_TCP, TCP_USER_TIMEOUT, &timeout_ms, sizeof(timeout_ms));
    if (socket_temp == -1) {
      printf("socket error\n");
      pthread_mutex_lock(&connect_mutex);
      connect_flag = 0;
      pthread_mutex_unlock(&connect_mutex);
      sleep(5);
      continue;
    }
    struct sockaddr_in server_addr;
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(9000);
    server_addr.sin_addr.s_addr = inet_addr(CONNECT_IP);
    int ret = connect(socket_temp, (struct sockaddr *)&server_addr,
                      sizeof(server_addr));
    if (ret == -1) {
      printf("connect error\n");
      close(socket_temp);
      pthread_mutex_lock(&connect_mutex);
      connect_flag = 0;
      pthread_mutex_unlock(&connect_mutex);
      sleep(5);
      continue;
    } else if (ret == 0) {
      printf("connect success\n");
      pthread_mutex_lock(&connect_mutex);
      connect_flag = 1;
      socket_fd_source = socket_temp;
      pthread_mutex_unlock(&connect_mutex);
    }
    pthread_create(&cmd_tid, NULL, cmd_thread, (void *)(intptr_t)socket_temp);
    pthread_create(&heart_tid, NULL, heart_thread, NULL);
    pthread_create(&online_send_tid, NULL, online_send_thread, NULL);

    pthread_join(heart_tid, NULL);
    pthread_join(online_send_tid, NULL);
    shutdown(socket_temp, SHUT_RDWR);
    pthread_join(cmd_tid, NULL);
    close(socket_temp);
  }
  printf("异常结束(不可能走到这里)\n");
  dev_package_destory();
  pool_destroy(thread_pool);
}