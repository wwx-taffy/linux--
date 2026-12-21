# 嵌入式 Linux 智能网关监控系统（设备端 + 中转服务端）

基于 **i.MX6ULL (Linux C)** 设备端与 **Linux C `epoll` + MQTT** 中转服务端构建的智能网关通信与控制系统。

## 核心模块与文件结构

| 模块 | 核心文件 | 功能说明 |
| --- | --- | --- |
| **设备端（i.MX6ULL）** | `imx6ull_device.c`、`imx6ull_device_control.c`、`device_real_*.c/.h` | 外设采集与控制（GPIO LED、`/dev/dht11` 温湿度、RS485 Modbus RTU 8 路继电器）、`klogctl` 内核日志消抖检测 DHT11 在线状态、`TCP_USER_TIMEOUT` 半开连接检测与断线重连、本地文件队列断网续传、硬件 RTC 同步 |
| **线程池** | `thread_pool.h`、`thread_pool.c` | 基于 `pthread_mutex` + `pthread_cond` 的轻量级线程池，异步承接耗时 10 秒的 DHT11 滑动窗口在线检测，避免阻塞命令接收线程 |
| **中转服务端** | `server.c`、`server_function.h/.c`、`server_cloud_order_run.h/.c` | `epoll`（LT 模式）管理多设备 TCP 长连接、9 字节定长包头拆包防粘包、每秒心跳超时巡检、同 ID 重连顶替旧连接、`libmosquitto` 双向桥接 MQTT |
| **测试云端 & 工具** | `cloud.c`、`modbus-test.c`、`modbusheadfile.h` | MQTT 命令行控制/状态解析终端（`cJSON`）；RS485 Modbus RTU 独立串口验证工具 |
| **构建配置** | `makefile`、`CMakeLists.txt` | 支持 x86 本机编译、ASan 内存检错编译（`make memory`）及 ARM 交叉编译（`make arm`） |

## 通信协议设计

设备端与中转服务端之间基于 TCP 长连接采用 **9 字节定长包头 + 变长负载** 帧格式处理粘包与拆包：

```text
+------------------+------------+-------------------+--------------------+
| dev_id (4B 大端) | type (1B)  | data_len (4B 大端) | payload (JSON/文本) |
+------------------+------------+-------------------+--------------------+
```

- **上行消息类型（设备 → 服务端 → MQTT）**：
  - `'0'` 心跳帧（每 3 秒一次，服务端超过 10 秒未收到判定超时下线）
  - `'1'` 即时状态消息（`gateway/devices/msg/data/{id}`）
  - `'2'` 命令执行回执（`gateway/devices/reply/data/{id}`）
  - `'3'` 周期上报快照（每 60 秒一次，`gateway/devices/msg/report/{id}`）
- **下行消息类型（MQTT → 服务端 → 设备）**：
  - `'0'` 控制指令（负载格式 `[000001]LED ON`、`[000002]RELAY1 ON` 等，带递增单号用于回执匹配）

## 关键工程机制

1. **半开连接与安全退连**：设备端开启 `TCP_USER_TIMEOUT`（10 秒）快速感知拔网线断连；断线回收线程时先 `shutdown(SHUT_RDWR)` 唤醒阻塞读线程，待 `pthread_join` 完成后再 `close(fd)`，避免文件描述符被复用产生竞态。
2. **本地文件队列断网续传**：断网期间周期上报写入 `./storage_file`；队列超过 2000 行时通过临时文件 + `rename` 原子裁剪最早 400 行并修正读偏移；重连后 `online_send_thread` 按 `ftello`/`fseek` 断点逐行补发（每 3 秒穿插心跳防超时），全部发完后 `ftruncate` 清空。
3. **DHT11 在线判据防误报**：由于原厂 DHT11 驱动偶发 `response error`，通过 `klogctl(3, ...)` 读取内核环形日志，在 10 秒滑动窗口内统计错误增量（阈值 ≥ 6 判离线），避免单次采集失败误报掉线。
4. **并发与串口互斥**：中转服务端在 MQTT 下行回调中通过锁内 `dup(fd)` 脱离全局锁再写 TCP；设备端分别使用独立互斥锁隔离连接状态、继电器状态缓存、RS485 串口总线与本地续传文件。

## 编译方式

```bash
# 本机 x86 编译（需安装 libmosquitto-dev、libcjson-dev）
make

# 启用 AddressSanitizer 内存检测编译
make memory

# i.MX6ULL 设备端交叉编译
make arm
```
