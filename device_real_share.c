#include "device_real_headfile.h"
#include "thread_pool.h"
int DHT11_online_flag = DHT11_CLOSE;

int write_full(int fd, char *buf, int len) {
  int total = 0;
  while (total < len) {
    int ret = write(fd, buf + total, len - total);
    if (ret < 0) {
      if (errno == EINTR)
        continue;
      perror("write error");
      return -1;
    } else if (ret == 0) {
      perror("write 0 bit");
      return -1;
    }
    total += ret;
  }
  return total;
}

int read_full(int fd, char *buf, int len) {
  int total = 0;
  while (total < len) {
    int ret = read(fd, buf + total, len - total);
    if (ret < 0) {
      if (errno == EINTR)
        continue;
      perror("read error");
      return -1;
    } else if (ret == 0) {
      printf("peer closed the connection\n");
      return -1;
    }
    total += ret;
  }
  return total;
}

int send_msg(char type, int data_len, char *data) {
  int dev_id = htonl(DEV_ID);
  int len = htonl(data_len);

  pthread_mutex_lock(&connect_mutex);
  if(!connect_flag)
   goto fail;
  if (write_full(socket_fd_source, (char *)&dev_id, 4) < 0)
    goto fail;
  if (write_full(socket_fd_source, &type, 1) < 0)
    goto fail;
  if (write_full(socket_fd_source, (char *)&len, 4) < 0)
    goto fail;
  if (write_full(socket_fd_source, data, data_len) < 0)
    goto fail;
  pthread_mutex_unlock(&connect_mutex);
  return 0;

fail:
  printf("send_msg failed,link is down(MSG GO TO FILE)\n");
  connect_flag = 0;
  pthread_mutex_unlock(&connect_mutex);
  return -1;
}

int recv_msg(int fd, char *type, char **data, int *data_len) {
  int dev_id, len;

  if (read_full(fd, (char *)&dev_id, 4) < 0) {
    printf("read server id error\n");
    return -1;
  }
  if (read_full(fd, type, 1) < 0) {
    printf("read type error\n");
    return -1;
  }
  if (read_full(fd, (char *)&len, 4) < 0) {
    printf("read data len error\n");
    return -1;
  }
  len = ntohl(len);
  if (len < 0 || len > 1024) {
    printf("recv data len error\n");
    return -1;
  }

  char *buf = malloc(len + 1);
  if (buf == NULL) {
    printf("malloc recv_buf error\n");
    return -1;
  }

  if (read_full(fd, buf, len) < 0) {
    printf("read data error\n");
    free(buf);
    return -1;
  }
  buf[len] = '\0';
  *data = buf;
  *data_len = len;
  return 0;
}

void *heart_thread(void *arg) {
  while (1) {
    int temp_flag = 1;
    pthread_mutex_lock(&connect_mutex);
    temp_flag = connect_flag;
    pthread_mutex_unlock(&connect_mutex);
    if (!temp_flag)
      return NULL;
    sleep(3);
    send_msg(DEV_SEND_TYPE_HEART, 0, NULL);
  }
}

int online_send() {
  time_t t_pre = time(NULL);
  int ret = 0;
  char type;
  char read_buf[512];
  char msg_buf[512];
  pthread_mutex_lock(&STORAGE_FILE_MUTEX);
  FILE*fp =fopen("./storage_file","a+");
  if(!fp)
  {
    printf("open storage_file error\n");
    pthread_mutex_unlock(&STORAGE_FILE_MUTEX);
    return -1;
  }
  while (1) {
    time_t t_now = time(NULL);
    if (t_now - t_pre >= 3) {
      send_msg(DEV_SEND_TYPE_HEART, 0, NULL);
      break;
    } 
    else 
    {
      fseek(fp,offset_now,SEEK_SET);
      off_t temp1 =ftello(fp);
      char* c = fgets(read_buf,sizeof(read_buf),fp);
      if(c==NULL||*c==EOF)
        break;
      off_t temp2 =ftello(fp);
      offset_now += temp2-temp1;
      char* n =strchr(read_buf,'\n');
      type =read_buf[0];
      if (n == NULL || n <= c + 1) continue;
      memset(msg_buf,0,sizeof(msg_buf));
      strncpy(msg_buf,read_buf+1,n-c-1);
      ret = send_msg(type,strlen(msg_buf),msg_buf);
      if(ret<0)
      {
        offset_now = offset_pre;
        fclose(fp);
        pthread_mutex_unlock(&STORAGE_FILE_MUTEX);
        return -1;
      }
      else
      offset_pre = offset_now;
    }
  }
  fclose(fp);
  pthread_mutex_unlock(&STORAGE_FILE_MUTEX);
  return 0;
}

off_t get_file_size(int fd)
{
    off_t save = lseek(fd, 0, SEEK_CUR);
    if (save == -1)
        return -1;

    off_t size = lseek(fd, 0, SEEK_END);

    lseek(fd, save, SEEK_SET);
    return size;
}


void *online_send_thread(void *arg) {
  int temp_flag;
  while (1) {
    pthread_mutex_lock(&connect_mutex);
    temp_flag = connect_flag;
    pthread_mutex_unlock(&connect_mutex);
    if (!temp_flag)
    return NULL;
    pthread_mutex_lock(&STORAGE_FILE_MUTEX);
    int storage_fd =open("./storage_file",O_RDWR|O_CREAT|O_APPEND,0644);
    if(storage_fd<0)
    {
      printf("open storage_file error\n");
      pthread_mutex_unlock(&STORAGE_FILE_MUTEX);
      break;
    }
    int num = get_file_size(storage_fd);
    if(num<=offset_pre)
    {
      ftruncate(storage_fd, 0);
      close(storage_fd);
      offset_pre = 0;
      offset_now = 0;
      pthread_mutex_unlock(&STORAGE_FILE_MUTEX);
      break;
    }
    else
    {
      close(storage_fd);
      pthread_mutex_unlock(&STORAGE_FILE_MUTEX);
      int ret =online_send();
      if(ret<0)
      break;
    }
  }
  return NULL;
}

void clear_file()
{
  char buf[512];
  int count=0;
  off_t offset=0;
  pthread_mutex_lock(&STORAGE_FILE_MUTEX);
  FILE* fp =fopen("./storage_file","rb");
  if(fp==NULL)
  {
    pthread_mutex_unlock(&STORAGE_FILE_MUTEX);
    return;
  }
  while (1)
  {
    long temp1 = ftell(fp);
    char *c = fgets(buf,sizeof(buf),fp);
    long temp2 = ftell(fp);
    if(count<400)
    offset +=temp2-temp1;
    if(c==NULL)
    break;
    count++;
  }
  if(count>=2000)
  {
    FILE* temp_fp =fopen("./storage_file_temp","wb");
    if(!temp_fp)
    {
      fclose(fp);
      pthread_mutex_unlock(&STORAGE_FILE_MUTEX);
      return;
    }
    fseek(fp,offset,SEEK_SET);
    while (1)
    {
       char *c = fgets(buf,sizeof(buf),fp);
       if(c==NULL)
       break;
       fprintf(temp_fp,"%s",buf);
    }
    if(offset_now<=offset)
    {
      offset_now = 0;
      offset_pre = offset_now; 
    }
    else
    {
      offset_now -= offset;
      offset_pre = offset_now; 
    }
    fflush(temp_fp);
    fclose(temp_fp);
    rename("./storage_file_temp","./storage_file");
  }
  fclose(fp);
  pthread_mutex_unlock(&STORAGE_FILE_MUTEX);
}

void write_to_storage(char*msg_buf,char type)
{
  clear_file();
  pthread_mutex_lock(&STORAGE_FILE_MUTEX);
  int storage_fd =open("./storage_file",O_RDWR|O_CREAT|O_APPEND,0644);
  if(storage_fd<0)
  {
    printf("open storage_file error\n");
    pthread_mutex_unlock(&STORAGE_FILE_MUTEX);
    return;
  }
  char n ='\n';
  write_full(storage_fd,&type,1);
  write_full(storage_fd,msg_buf,strlen(msg_buf));
  write_full(storage_fd,&n,1);
  close(storage_fd);
  pthread_mutex_unlock(&STORAGE_FILE_MUTEX);
}



void *report_thread(void *arg) {
  char msg_buf[512];
  while (1) {
    if (dev_package_num > 0) {
      int led =
          ((struct led_Status *)(dev_package_msg[0].dev_Status))->led_status;
      int dht = ((struct DHT11_Status *)(dev_package_msg[1].dev_Status))
                    ->DHT11_status;
      int temp = 0, hum = 0;
      char temp_str[16] = "null";
      char hum_str[16] = "null";
      int got;

      dht11_online_check();
      if (DHT11_online_flag && dht == DHT11_ON &&
          (got = read_dht11(&temp, &hum))) {
        snprintf(temp_str, sizeof(temp_str), "%d", temp);
        snprintf(hum_str, sizeof(hum_str), "%d", hum);
      } else {
        snprintf(temp_str, sizeof(temp_str), "null");
        snprintf(hum_str, sizeof(hum_str), "null");
      }
      snprintf(msg_buf, sizeof(msg_buf),
               "{\"LED\":%s,\"DHT11\":%s,\"DHT11_ONLINE\":%s,\"TEMP\":%s,"
               "\"HUM\":%s,\"TIME\":%lld}",
               led == LED_ON ? "true" : "false",
               dht == DHT11_ON ? "true" : "false",
               DHT11_online_flag ? "true" : "false", temp_str, hum_str,
               (long long)time(NULL));
      if (send_msg(DEV_SEND_TYPE_REPORT, strlen(msg_buf), msg_buf) < 0)
      write_to_storage(msg_buf, DEV_SEND_TYPE_REPORT);
    }
    int temp_order = 0;
    pthread_mutex_lock(&RELAY_BUS_MUTEX);
    Relay_order_run(REPORT_ORDER_FLAG, relay_table[0].frame, relay_table[0].len,
                    &temp_order);
    pthread_mutex_unlock(&RELAY_BUS_MUTEX);

    fflush(stdout);
    sleep(50);
  }
  return NULL;
}

/* 收云端命令并拆出订单号,再把命令体交给 handle_cloud_order。
 * payload 形如 "[000001]led on":
 *   订单号被方括号包着,必须先定位 '[' 和 ']',
 *   再把 ']' 之后的部分当命令体。顺序反了会把前缀带进命令,匹配不上 */
void *cmd_thread(void *arg) {
  int socket_fd = (int)(intptr_t)arg;
  while (1) {
    char recv_type;
    int data_recv_len;
    char *recv_buf;
    int ret;
    char *s_start;
    char *s_end;

    ret = recv_msg(socket_fd, &recv_type, &recv_buf, &data_recv_len);
    if (ret < 0) {
      pthread_mutex_lock(&connect_mutex);
      connect_flag = 0;
      pthread_mutex_unlock(&connect_mutex);
      return NULL;
    }

    long long order_id = -1;
    s_start = strchr(recv_buf, '[');
    s_end = strchr(recv_buf, ']');
    if (s_start == NULL || s_end == NULL || s_end < s_start) {
      free(recv_buf);
      printf("order don't include []\n");
      continue;
    }
    ret = sscanf(s_start, "[%lld]", &order_id);
    if (ret <= 0 || order_id < 0) {
      free(recv_buf);
      printf("sscanf order_id  error\n");
      continue;
    }
    if (recv_type == SERVER_SEND_TYPE_CLOUD_ORDER) {
      handle_cloud_order(s_end + 1, order_id);
    }
    free(recv_buf);
  }
  return NULL;
}