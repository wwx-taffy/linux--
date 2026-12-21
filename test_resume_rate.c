/*
 * test_resume_rate.c —— 智能网关设备端「断网续传成功率」自动化基准测试程序
 *
 * 测试原理：
 *   1. 零侵入链接设备端真实业务代码：device_real_share.c / thread_pool.c / device_real_order_*.c
 *   2. 内置本地 Mock 网关服务端，严格按真实协议帧 [dev_id 4B][type 1B][len 4B][JSON] 解析与去重计数
 *   3. 覆盖四大典型工况：
 *      - 工况 1：常规断网恢复（模拟连续采集中经历 5 次断网重连，验证正常断网期间 0 丢包续传）
 *      - 工况 2：长时断网大批量积压（断网积压 1500 条数据后恢复联网，验证批量补传完整性）
 *      - 工况 3：超 2000 行上限滚动裁剪（断网写入 2200 条触发 clear_file + rename，验证最新 1800 条无损保留）
 *      - 工况 4：极端高压——高速补传中途遭遇毫秒级二次闪断 RST（观测内核发送缓冲区未确认帧边界与断点恢复）
 *
 * 编译运行（普通模式）：
 *   gcc -Wall -O2 -o test_resume_rate test_resume_rate.c \
 *       device_real_order_run.c device_real_order_init.c \
 *       device_real_share.c imx6ull_device_control.c thread_pool.c -pthread
 *   ./test_resume_rate
 *
 * 编译运行（开启 ASan 内存越界与泄漏检测）：
 *   gcc -Wall -fsanitize=address -fno-omit-frame-pointer -g -o test_resume_rate \
 *       test_resume_rate.c device_real_order_run.c device_real_order_init.c \
 *       device_real_share.c imx6ull_device_control.c thread_pool.c -pthread
 *   ./test_resume_rate
 */

#include "device_real_headfile.h"
#include "thread_pool.h"
#include <netinet/tcp.h>
#include <sys/stat.h>

/* ==================== 链接业务模块所需的全局变量 ==================== */
pthread_mutex_t connect_mutex = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t RELAY_MUTEX = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t RELAY_BUS_MUTEX = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t STORAGE_FILE_MUTEX = PTHREAD_MUTEX_INITIALIZER;

int DEV_ID = 1003;
volatile int connect_flag = 0;
int socket_fd_source = -1;
pool *thread_pool = NULL;
off_t offset_now = 0;
off_t offset_pre = 0;

/* ==================== 测试统计与服务端控制结构 ==================== */
#define MAX_TEST_SEQ 10000

typedef struct {
    pthread_mutex_t ctrl_lock;
    int listen_fd;
    int active_cfd;
    int port;
    volatile int server_running;
    volatile int net_online;         /* 1 = 网络连通（监听开启），0 = 断网（关闭监听与当前连接） */
    volatile int drop_after_recv;    /* >0 时，收到指定包数后在服务端强行发 RST 模拟补传中途闪断 */

    pthread_mutex_t stat_lock;
    int recv_count_map[MAX_TEST_SEQ];
    int unique_received;
    int duplicate_received;
    int corrupted_frames;
    int heartbeats_received;
} mock_server_t;

static mock_server_t g_srv;

static long long now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000LL + tv.tv_usec / 1000;
}

static long get_storage_bytes(void) {
    struct stat st;
    if (stat("./storage_file", &st) < 0)
        return -1;
    return (long)st.st_size;
}

static int open_listen_on_port(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    int rcvbuf = 4096;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
#ifdef SO_REUSEPORT
    setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &opt, sizeof(opt));
#endif
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(fd, 16) < 0) {
        close(fd);
        return -1;
    }
    if (port == 0) {
        socklen_t alen = sizeof(addr);
        getsockname(fd, (struct sockaddr *)&addr, &alen);
        g_srv.port = ntohs(addr.sin_port);
    }
    return fd;
}

/* 真实模拟网络通断：断网时彻底关闭服务端监听 fd 与已连接 fd，使客户端 connect 真实失败 */
static void set_network_state(int online) {
    pthread_mutex_lock(&g_srv.ctrl_lock);
    if (online && !g_srv.net_online) {
        g_srv.listen_fd = open_listen_on_port(g_srv.port);
        g_srv.net_online = 1;
    } else if (!online && g_srv.net_online) {
        g_srv.net_online = 0;
        if (g_srv.listen_fd >= 0) {
            close(g_srv.listen_fd);
            g_srv.listen_fd = -1;
        }
        if (g_srv.active_cfd >= 0) {
            shutdown(g_srv.active_cfd, SHUT_RDWR);
        }
    }
    pthread_mutex_unlock(&g_srv.ctrl_lock);
}

static int srv_read_full(int fd, char *buf, int len) {
    int total = 0;
    while (total < len) {
        int r = read(fd, buf + total, len - total);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) return -1;
        total += r;
    }
    return total;
}

static int parse_and_check_seq(const char *json, int len) {
    if (len < 10 || json[0] != '{' || json[len - 1] != '}')
        return -1;
    const char *p = strstr(json, "\"SEQ\":");
    if (!p)
        return -1;
    int seq = -1;
    if (sscanf(p + 6, "%d", &seq) != 1 || seq < 0 || seq >= MAX_TEST_SEQ)
        return -1;
    if (!strstr(json, "\"TIME\":"))
        return -1;
    return seq;
}

static void *mock_server_thread(void *arg) {
    (void)arg;
    while (g_srv.server_running) {
        int lfd = -1;
        pthread_mutex_lock(&g_srv.ctrl_lock);
        if (g_srv.net_online)
            lfd = g_srv.listen_fd;
        pthread_mutex_unlock(&g_srv.ctrl_lock);

        if (lfd < 0) {
            usleep(10000);
            continue;
        }

        struct sockaddr_in cli_addr;
        socklen_t cli_len = sizeof(cli_addr);
        int cfd = accept(lfd, (struct sockaddr *)&cli_addr, &cli_len);
        if (cfd < 0) {
            usleep(10000);
            continue;
        }

        pthread_mutex_lock(&g_srv.ctrl_lock);
        if (!g_srv.net_online) {
            close(cfd);
            pthread_mutex_unlock(&g_srv.ctrl_lock);
            continue;
        }
        g_srv.active_cfd = cfd;
        pthread_mutex_unlock(&g_srv.ctrl_lock);

        int cur_session_recv = 0;
        while (g_srv.server_running) {
            int net_id = 0, net_len = 0;
            char type = 0;
            if (srv_read_full(cfd, (char *)&net_id, 4) < 0) break;
            if (srv_read_full(cfd, &type, 1) < 0) break;
            if (srv_read_full(cfd, (char *)&net_len, 4) < 0) break;

            int len = ntohl(net_len);
            if (len < 0 || len > 4096) {
                pthread_mutex_lock(&g_srv.stat_lock);
                g_srv.corrupted_frames++;
                pthread_mutex_unlock(&g_srv.stat_lock);
                break;
            }

            char payload[4097];
            if (len > 0) {
                if (srv_read_full(cfd, payload, len) < 0) break;
            }
            payload[len] = '\0';

            pthread_mutex_lock(&g_srv.stat_lock);
            if (type == DEV_SEND_TYPE_HEART) {
                g_srv.heartbeats_received++;
            } else if (type == DEV_SEND_TYPE_REPORT) {
                int seq = parse_and_check_seq(payload, len);
                if (seq < 0) {
                    g_srv.corrupted_frames++;
                } else {
                    if (g_srv.recv_count_map[seq] == 0)
                        g_srv.unique_received++;
                    else
                        g_srv.duplicate_received++;
                    g_srv.recv_count_map[seq]++;
                }
                cur_session_recv++;
            }
            pthread_mutex_unlock(&g_srv.stat_lock);

            if (g_srv.drop_after_recv > 0 && cur_session_recv >= g_srv.drop_after_recv) {
                g_srv.drop_after_recv = 0;
                struct linger lg = {1, 0};
                setsockopt(cfd, SOL_SOCKET, SO_LINGER, &lg, sizeof(lg));
                break;
            }
        }

        pthread_mutex_lock(&g_srv.ctrl_lock);
        g_srv.active_cfd = -1;
        pthread_mutex_unlock(&g_srv.ctrl_lock);
        close(cfd);
    }
    return NULL;
}

static void init_mock_server(void) {
    memset(&g_srv, 0, sizeof(g_srv));
    pthread_mutex_init(&g_srv.ctrl_lock, NULL);
    pthread_mutex_init(&g_srv.stat_lock, NULL);
    g_srv.active_cfd = -1;
    g_srv.listen_fd = open_listen_on_port(0);
    if (g_srv.listen_fd < 0) {
        perror("init_mock_server");
        exit(1);
    }
    g_srv.net_online = 1;
    g_srv.server_running = 1;
}

static void reset_stats(void) {
    pthread_mutex_lock(&g_srv.stat_lock);
    memset(g_srv.recv_count_map, 0, sizeof(g_srv.recv_count_map));
    g_srv.unique_received = 0;
    g_srv.duplicate_received = 0;
    g_srv.corrupted_frames = 0;
    g_srv.heartbeats_received = 0;
    g_srv.drop_after_recv = 0;
    pthread_mutex_unlock(&g_srv.stat_lock);

    unlink("./storage_file");
    unlink("./storage_file_temp");
    offset_now = 0;
    offset_pre = 0;
}

/* ==================== 复刻设备端真实重连管理线程 ==================== */
static volatile int g_dev_loop_run = 0;

static void *device_conn_manager_thread(void *arg) {
    (void)arg;
    while (g_dev_loop_run) {
        int socket_temp = socket(AF_INET, SOCK_STREAM, 0);
        if (socket_temp < 0) {
            usleep(30000);
            continue;
        }
        unsigned int timeout_ms = 1000;
        setsockopt(socket_temp, IPPROTO_TCP, TCP_USER_TIMEOUT, &timeout_ms, sizeof(timeout_ms));
        /* 限制本地回环测试 Socket 发送缓冲区为最小页大小，贴近真实物理网卡带宽延迟积，避免回环 2.5MB 大缓冲一次性吞入全部测试包 */
        int sndbuf = 4096;
        setsockopt(socket_temp, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

        struct sockaddr_in srv_addr;
        memset(&srv_addr, 0, sizeof(srv_addr));
        srv_addr.sin_family = AF_INET;
        srv_addr.sin_port = htons(g_srv.port);
        srv_addr.sin_addr.s_addr = inet_addr("127.0.0.1");

        if (connect(socket_temp, (struct sockaddr *)&srv_addr, sizeof(srv_addr)) < 0) {
            close(socket_temp);
            usleep(30000);
            continue;
        }

        pthread_mutex_lock(&connect_mutex);
        socket_fd_source = socket_temp;
        connect_flag = 1;
        pthread_mutex_unlock(&connect_mutex);

        pthread_t online_tid, cmd_tid;
        pthread_create(&online_tid, NULL, online_send_thread, NULL);
        pthread_create(&cmd_tid, NULL, cmd_thread, (void *)(intptr_t)socket_temp);

        while (g_dev_loop_run) {
            int cf;
            pthread_mutex_lock(&connect_mutex);
            cf = connect_flag;
            pthread_mutex_unlock(&connect_mutex);
            if (!cf) break;
            usleep(10000);
        }

        pthread_mutex_lock(&connect_mutex);
        connect_flag = 0;
        pthread_mutex_unlock(&connect_mutex);

        pthread_join(online_tid, NULL);
        shutdown(socket_temp, SHUT_RDWR);
        pthread_join(cmd_tid, NULL);
        close(socket_temp);
    }
    return NULL;
}

/* ==================== 四大测试场景 ==================== */

typedef struct {
    const char *name;
    int generated;
    int offline_saved;
    int expected_deliver;
    int actual_unique;
    int duplicates;
    int corrupted;
    long final_file_size;
    long long elapsed_ms;
    double success_rate;
} case_report_t;

/* 工况 1：500 包连续采集中经历 5 次断网与恢复 */
static case_report_t run_case1_multi_outage(void) {
    case_report_t rep;
    memset(&rep, 0, sizeof(rep));
    rep.name = "工况1: 500包连续采集中 5 次断网恢复";

    reset_stats();
    set_network_state(1);
    g_dev_loop_run = 1;

    pthread_t mgr_tid;
    pthread_create(&mgr_tid, NULL, device_conn_manager_thread, NULL);
    usleep(60000);

    const int TOTAL = 500;
    long long t0 = now_ms();
    char msg[256];

    for (int seq = 0; seq < TOTAL; seq++) {
        int phase = seq % 100;
        if (phase == 25) {
            set_network_state(0); /* 断开服务端网络 */
            usleep(25000);        /* 等待设备侧 cmd_thread 感知对端断开（模拟常规采样间隔内断网） */
        } else if (phase == 65) {
            set_network_state(1); /* 恢复服务端网络 */
        }

        snprintf(msg, sizeof(msg),
                 "{\"SEQ\":%d,\"LED\":false,\"DHT11\":true,\"DHT11_ONLINE\":true,"
                 "\"TEMP\":%d,\"HUM\":%d,\"TIME\":%lld}",
                 seq, 22 + (seq % 6), 50 + (seq % 10), (long long)time(NULL));

        if (send_msg(DEV_SEND_TYPE_REPORT, strlen(msg), msg) < 0) {
            write_to_storage(msg, DEV_SEND_TYPE_REPORT);
            rep.offline_saved++;
        }
        rep.generated++;
        usleep(4000);
    }

    set_network_state(1);
    for (int wait = 0; wait < 100; wait++) {
        pthread_mutex_lock(&g_srv.stat_lock);
        int got = g_srv.unique_received;
        pthread_mutex_unlock(&g_srv.stat_lock);
        if (got >= TOTAL && get_storage_bytes() == 0)
            break;
        usleep(50000);
    }

    rep.elapsed_ms = now_ms() - t0;
    g_dev_loop_run = 0;
    pthread_join(mgr_tid, NULL);

    rep.expected_deliver = TOTAL;
    rep.actual_unique = g_srv.unique_received;
    rep.duplicates = g_srv.duplicate_received;
    rep.corrupted = g_srv.corrupted_frames;
    rep.final_file_size = get_storage_bytes();
    rep.success_rate = 100.0 * rep.actual_unique / rep.expected_deliver;
    return rep;
}

/* 工况 2：长时断网积压 1500 条数据后一次性重连恢复 */
static case_report_t run_case2_batch_offline(void) {
    case_report_t rep;
    memset(&rep, 0, sizeof(rep));
    rep.name = "工况2: 断网积压 1500 包后重连一次性补传";

    reset_stats();
    set_network_state(0);
    connect_flag = 0;
    socket_fd_source = -1;

    const int TOTAL = 1500;
    long long t0 = now_ms();
    char msg[256];

    for (int seq = 0; seq < TOTAL; seq++) {
        snprintf(msg, sizeof(msg),
                 "{\"SEQ\":%d,\"TEMP\":%d,\"HUM\":58,\"TIME\":%lld}",
                 seq, 21 + (seq % 8), (long long)time(NULL));
        if (send_msg(DEV_SEND_TYPE_REPORT, strlen(msg), msg) < 0) {
            write_to_storage(msg, DEV_SEND_TYPE_REPORT);
            rep.offline_saved++;
        }
        rep.generated++;
    }

    set_network_state(1);
    g_dev_loop_run = 1;
    pthread_t mgr_tid;
    pthread_create(&mgr_tid, NULL, device_conn_manager_thread, NULL);

    for (int wait = 0; wait < 120; wait++) {
        pthread_mutex_lock(&g_srv.stat_lock);
        int got = g_srv.unique_received;
        pthread_mutex_unlock(&g_srv.stat_lock);
        if (got >= TOTAL && get_storage_bytes() == 0)
            break;
        usleep(50000);
    }

    rep.elapsed_ms = now_ms() - t0;
    g_dev_loop_run = 0;
    pthread_join(mgr_tid, NULL);

    rep.expected_deliver = TOTAL;
    rep.actual_unique = g_srv.unique_received;
    rep.duplicates = g_srv.duplicate_received;
    rep.corrupted = g_srv.corrupted_frames;
    rep.final_file_size = get_storage_bytes();
    rep.success_rate = 100.0 * rep.actual_unique / rep.expected_deliver;
    return rep;
}

/* 工况 3：超 2000 行上限触发 clear_file() 滚动裁剪（写入 2200 条应精确保留最新 1800 条） */
static case_report_t run_case3_rolling_trim(void) {
    case_report_t rep;
    memset(&rep, 0, sizeof(rep));
    rep.name = "工况3: 2200包超限滚动裁剪(保留最新1800包)";

    reset_stats();
    set_network_state(0);
    connect_flag = 0;
    socket_fd_source = -1;

    const int TOTAL = 2200;
    const int EXPECTED_KEEP = 1800;
    long long t0 = now_ms();
    char msg[256];

    for (int seq = 0; seq < TOTAL; seq++) {
        snprintf(msg, sizeof(msg),
                 "{\"SEQ\":%d,\"TEMP\":26,\"HUM\":60,\"TIME\":%lld}",
                 seq, (long long)time(NULL));
        write_to_storage(msg, DEV_SEND_TYPE_REPORT);
        rep.offline_saved++;
        rep.generated++;
    }

    set_network_state(1);
    g_dev_loop_run = 1;
    pthread_t mgr_tid;
    pthread_create(&mgr_tid, NULL, device_conn_manager_thread, NULL);

    for (int wait = 0; wait < 120; wait++) {
        pthread_mutex_lock(&g_srv.stat_lock);
        int got = g_srv.unique_received;
        pthread_mutex_unlock(&g_srv.stat_lock);
        if (got >= EXPECTED_KEEP && get_storage_bytes() == 0)
            break;
        usleep(50000);
    }

    rep.elapsed_ms = now_ms() - t0;
    g_dev_loop_run = 0;
    pthread_join(mgr_tid, NULL);

    int exact_tail_hit = 0;
    pthread_mutex_lock(&g_srv.stat_lock);
    for (int s = 400; s < TOTAL; s++) {
        if (g_srv.recv_count_map[s] > 0)
            exact_tail_hit++;
    }
    pthread_mutex_unlock(&g_srv.stat_lock);

    rep.expected_deliver = EXPECTED_KEEP;
    rep.actual_unique = exact_tail_hit;
    rep.duplicates = g_srv.duplicate_received;
    rep.corrupted = g_srv.corrupted_frames;
    rep.final_file_size = get_storage_bytes();
    rep.success_rate = 100.0 * rep.actual_unique / rep.expected_deliver;
    return rep;
}

/* 工况 4：极端压力——全速补传 1000 包中途被服务端发 RST 强断，观测内核在途帧损耗与断点续传恢复 */
static case_report_t run_case4_mid_replay_rst(void) {
    case_report_t rep;
    memset(&rep, 0, sizeof(rep));
    rep.name = "工况4: 1000包全速补传中途遭遇 RST 强断";

    reset_stats();
    set_network_state(0);
    connect_flag = 0;
    socket_fd_source = -1;

    const int TOTAL = 1000;
    long long t0 = now_ms();
    char msg[256];

    for (int seq = 0; seq < TOTAL; seq++) {
        snprintf(msg, sizeof(msg),
                 "{\"SEQ\":%d,\"TEMP\":%d,\"HUM\":55,\"TIME\":%lld}",
                 seq, 20 + (seq % 10), (long long)time(NULL));
        write_to_storage(msg, DEV_SEND_TYPE_REPORT);
        rep.offline_saved++;
        rep.generated++;
    }

    g_srv.drop_after_recv = 400;
    set_network_state(1);
    g_dev_loop_run = 1;

    pthread_t mgr_tid;
    pthread_create(&mgr_tid, NULL, device_conn_manager_thread, NULL);

    for (int wait = 0; wait < 120; wait++) {
        if (get_storage_bytes() == 0 && g_srv.drop_after_recv == 0) {
            usleep(80000);
            break;
        }
        usleep(50000);
    }

    rep.elapsed_ms = now_ms() - t0;
    g_dev_loop_run = 0;
    pthread_join(mgr_tid, NULL);

    rep.expected_deliver = TOTAL;
    rep.actual_unique = g_srv.unique_received;
    rep.duplicates = g_srv.duplicate_received;
    rep.corrupted = g_srv.corrupted_frames;
    rep.final_file_size = get_storage_bytes();
    rep.success_rate = 100.0 * rep.actual_unique / rep.expected_deliver;
    return rep;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, NULL, _IONBF, 0);

    init_mock_server();
    pthread_t srv_tid;
    pthread_create(&srv_tid, NULL, mock_server_thread, NULL);

    fprintf(stderr, "\n========================================================================================\n");
    fprintf(stderr, "         i.MX6ULL 智能网关 —— 断网续传成功率自动化基准测试 (本地测试端口 %d)\n", g_srv.port);
    fprintf(stderr, "========================================================================================\n");

    /* 将业务层的普通调试输出重定向到日志文件，保证测试终端报表清晰干净 */
    int saved_stdout = dup(STDOUT_FILENO);
    int saved_stderr = dup(STDERR_FILENO);
    int log_fd = open("/tmp/resume_bench_detail.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (log_fd >= 0) {
        dup2(log_fd, STDOUT_FILENO);
        dup2(log_fd, STDERR_FILENO);
        close(log_fd);
    }

    case_report_t r1 = run_case1_multi_outage();
    dprintf(saved_stderr, " [1/4] %s 完成 (耗时 %lld ms)\n", r1.name, r1.elapsed_ms);

    case_report_t r2 = run_case2_batch_offline();
    dprintf(saved_stderr, " [2/4] %s 完成 (耗时 %lld ms)\n", r2.name, r2.elapsed_ms);

    case_report_t r3 = run_case3_rolling_trim();
    dprintf(saved_stderr, " [3/4] %s 完成 (耗时 %lld ms)\n", r3.name, r3.elapsed_ms);

    case_report_t r4 = run_case4_mid_replay_rst();
    dprintf(saved_stderr, " [4/4] %s 完成 (耗时 %lld ms)\n", r4.name, r4.elapsed_ms);

    dup2(saved_stdout, STDOUT_FILENO);
    dup2(saved_stderr, STDERR_FILENO);
    close(saved_stdout);
    close(saved_stderr);

    g_srv.server_running = 0;
    set_network_state(0);
    pthread_join(srv_tid, NULL);
    unlink("./storage_file");
    unlink("./storage_file_temp");

    case_report_t all[4] = {r1, r2, r3, r4};
    printf("\n+----------------------------------------------+--------+--------+--------+--------+--------+----------+----------+\n");
    printf("| 测试工况                                     | 生成数 | 离线存 | 应送达 | 实送达 | 破损包 | 残留文件 | 续传成功 |\n");
    printf("+----------------------------------------------+--------+--------+--------+--------+--------+----------+----------+\n");
    for (int i = 0; i < 4; i++) {
        printf("| %-46s | %6d | %6d | %6d | %6d | %6d | %6ld B | %6.2f%%  |\n",
               all[i].name,
               all[i].generated,
               all[i].offline_saved,
               all[i].expected_deliver,
               all[i].actual_unique,
               all[i].corrupted,
               all[i].final_file_size,
               all[i].success_rate);
    }
    printf("+----------------------------------------------+--------+--------+--------+--------+--------+----------+----------+\n");
    printf("详细过程日志已保存至: /tmp/resume_bench_detail.log\n\n");
    return 0;
}
