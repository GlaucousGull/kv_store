#include <time.h>               // CLOCK_REALTIME、clock_gettime、struct timespec
#include <sys/time.h>           // gettimeofday、struct timeval
#include <errno.h>              // 错误码（EAGAIN、EBADF等）
#include <stdlib.h>             // malloc/free、NULL
#include <string.h>             // memcpy/strstr/strcmp/memset等
#include <unistd.h>             // close/recv/send/usleep等
#include <fcntl.h>              // fcntl（设置非阻塞）
#include <pthread.h>            // 线程/互斥锁/条件变量
#include <sys/socket.h>         // socket/connect/accept/setsockopt等
#include <netinet/in.h>         // sockaddr_in、htons/ntohs等
#include <netinet/tcp.h>        // TCP_KEEPIDLE/TCP_KEEPINTVL等
#include <arpa/inet.h>          // inet_pton/inet_ntop
#include <sys/select.h>         // select/fd_set等
#include "nty_coroutine.h"
#define ENABLE_MEMPOOL 0


int min(int a, int b) {
    return a < b ? a : b;
}

#if ENABLE_MEMPOOL

#include "kvs_alloc.h"

#else

// kv对内存获取方法（头文件内联实现，避免多重定义）
static inline void *kvs_malloc(size_t size) {
    return malloc(size);
}
// kv对内存释放方法（头文件内联实现，避免多重定义）
static inline void kvs_free(void *ptr) {
    free(ptr);
}
#endif

#define KVS_HANDSHAKE_MAGIC 0x0791
#define MAX_CONNECTIONS (1 << 16)  // 最大连接数 65536
#define HANDSHAKE_TIMEOUT_SEC 3    // 握手超时时间
#define RECV_BUFFER_SIZE 1024      // 业务消息接收缓冲区

// 全局变量：从机连接的fd（协程只读，线程只写，一主一从无并发，无需加锁）
static int g_slave_conn_fd = -1;
// 从机连接状态标记（1=已连接，0=未连接）
static int g_slave_connected = 0;
// 主机监听从机连接的端口（可自定义，比如和业务端口区分）
#define SLAVE_LISTEN_PORT 8080

// 全局调度器
static nty_schedule_t *nty_schedule = NULL;
// 主机协程调度器
static nty_schedule_t *host_nty_schedule = NULL;
// 定义消息处理器类型
typedef int (*msg_handler)(char *msg, int length, char *response);
static msg_handler kvs_handler = NULL;
static int g_slave_fd = -1; // 从机fd管理

/**
 * @brief 初始化从机管理模块
 */
void slave_manager_init(void) {
    g_slave_fd = -1;
}

/**
 * @brief 注册在线从机（握手成功后调用）
 * @param fd 从机socket
 */
void slave_register(int fd) {
    if (fd < 0) return;
    g_slave_fd = fd;
}

/**
 * @brief 移除离线从机（断开连接后调用）
 */
void slave_unregister(int fd) {
    g_slave_fd = -1;
}

/**
 * @brief 同步数据到从机
 * @param data 数据缓冲区
 * @param len 数据长度
 * @return 0成功，-1失败
 */
int sync_data_to_slaves(const char *data, int len) {
    if (g_slave_fd < 0) {
        return -1; // 无从机连接
    }
    ssize_t sent = send(g_slave_fd, data, len, 0);
    if (sent != len) {
        perror("sync to slave failed");
        return -1;
    }
    return 0;
}

// 封装客户端fd
typedef struct {
    int cli_fd;  // 客户端fd
} reader_arg_t;

// 区分客户端/从机连接
typedef enum {
    CONN_TYPE_UNKNOWN = 0,  // 错误状态
    CONN_TYPE_CLIENT,       // 客户端连接
    CONN_TYPE_SLAVE         // 从机连接
}ConnectionType;

// 连接状态机
typedef enum {
    CONN_STATE_INIT = 0,        // 新连接建立，未开始握手
    CONN_STATE_HANDSHAKING,     // 握手中
    CONN_STATE_AUTHENTICATED,   // 握手成功，可以进行业务处理
    CONN_STATE_CLOSED           // 连接关闭
}ConnectionState;;

// 连接上下文
typedef struct ConnectionCtx_s {
    int fd; // 连接fd
    ConnectionType type;     // 连接类型
    ConnectionState state;    // 连接状态
    time_t handshaking_deadline;    // 握手超时时间
} ConnectionCtx_t;

// 定义分布式 kv 握手协议
typedef struct __attribute__((packed)) handshake_hander_s {
    uint16_t magic; // 校验协议合法性
    uint16_t version;   // 版本号
    uint16_t conn_type; // 连接类型
    uint16_t reserved;  // 保留字段
}handshake_hander_t;

// 全局连接池
 ConnectionCtx_t* g_conn_pool = NULL;
/**
 * @brief 初始化全局连接上下文池
 * @return 0成功，-1失败
 */
static int conn_pool_init(void) {
    g_conn_pool = ( ConnectionCtx_t*)malloc(MAX_CONNECTIONS * sizeof(ConnectionCtx_t));
    if (!g_conn_pool) return -1;

    // 初始化所有连接为关闭状态
    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        g_conn_pool[i].fd = -1;
        g_conn_pool[i].state = CONN_STATE_CLOSED;
        g_conn_pool[i].type = CONN_TYPE_UNKNOWN;
    }
    return 0;
}

/**
 * @brief 关闭连接并释放上下文资源
 * @param fd 连接套接字
 */
void conn_close(int fd) {
    if (fd < 0 || fd >= MAX_CONNECTIONS) return;

    ConnectionCtx_t *ctx = &g_conn_pool[fd];
    if (ctx->state == CONN_STATE_CLOSED) return;

    // 从机断开，注销连接
    if (ctx->type == CONN_TYPE_SLAVE) {
        slave_unregister(fd);
    }

    // 关闭套接字 + 重置上下文
    close(fd);
    ctx->fd = -1;
    ctx->state = CONN_STATE_CLOSED;
    ctx->type = CONN_TYPE_UNKNOWN;
    ctx->handshaking_deadline = 0;
}

// 同步队列长度
#define SYNC_QUEUE_MAX 10000

// 同步队列结构体
typedef struct {
    char* data;
    int len;
} sync_item_t;

sync_item_t g_sync_queue[SYNC_QUEUE_MAX];
int g_queue_head = 0;   // 队列头部
int g_queue_tail = 0;   // 队列尾部
pthread_mutex_t g_queue_mutex = PTHREAD_MUTEX_INITIALIZER;   // 队列锁
pthread_cond_t  g_queue_cond = PTHREAD_COND_INITIALIZER;    // 队列信号量
int g_sync_complate = 0;    // 批量同步完成标记

/**
 * @brief 协程业务调用：同步数据到从机（只读全局fd，无锁，生产者）
 * @param data 待同步数据
 * @param len 数据长度
 * @return 0=成功，-1=失败
 */
int sync_data_to_slave(const char* data, int len) {
    // 快速失败：从机未连接
    if (!g_slave_connected || g_slave_conn_fd < 0 || !data || len <= 0) {
        printf("同步失败：从机未连接（fd=%d）\n", g_slave_conn_fd);
        return -1;
    }

    // 加锁入队（线程安全）
    pthread_mutex_lock(&g_queue_mutex);

    // printf("数据同步: %s\n", data);
    // 队列满了，阻塞
    int next_tail = (g_queue_tail + 1) % SYNC_QUEUE_MAX;
    while (next_tail == g_queue_head) {
        // printf("等待同步线程完成数据同步\n");
        pthread_cond_wait(&g_queue_cond, &g_queue_mutex);
    }
    
    // 复制数据到队列中
    g_sync_queue[g_queue_tail].data = kvs_malloc(len + 2);
    memcpy(g_sync_queue[g_queue_tail].data, data, len);
    memcpy(g_sync_queue[g_queue_tail].data + len, "\r\n", 2);
    g_sync_queue[g_queue_tail].len = len + 2;
    g_queue_tail = next_tail;

    pthread_cond_signal(&g_queue_cond); // 唤醒批量同步线程

    pthread_mutex_unlock(&g_queue_mutex);
    return 0;
}

// 线程同步函数（消费者）
void* batch_sync_coroutine(void* arg) {
    char batch_buf[8192] = {0}; // 正确的字符缓冲区
    int batch_len = 0;
    int batch_count = 0;
    const int BATCH_THRESHOLD = 200;
    const int SYNC_TIMEOUT_MS = 3000; // 超时时间：1000ms内没新数据，即使没攒够200条也发送

    while(1) {
        pthread_mutex_lock(&g_queue_mutex);

        // 队列为空时，先判断是否有未发送的批量数据（避免攒了一部分数据但一直等）
        if (g_queue_tail == g_queue_head) {
            g_sync_complate = 1;
            pthread_cond_signal(&g_queue_cond);
            
            // 若已有批量数据（没攒够200条但超时），先发送再等待
            if (batch_count > 0) {
                pthread_mutex_unlock(&g_queue_mutex);
                goto send_batch; // 跳转到发送逻辑
            }
            
            // 队列为空且无批量数据，阻塞等待新数据
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += SYNC_TIMEOUT_MS * 1000000; // 超时100ms
            if (ts.tv_nsec >= 1000000000) {
                ts.tv_sec += 1;
                ts.tv_nsec -= 1000000000;
            }
            // 带超时的等待：3000ms内没新数据就退出等待
            pthread_cond_timedwait(&g_queue_cond, &g_queue_mutex, &ts);
            g_sync_complate = 0;
            pthread_mutex_unlock(&g_queue_mutex);
            continue;
        }

        // 从队列取数据，攒数据（不立即发送）
        while(g_queue_head != g_queue_tail && batch_count < BATCH_THRESHOLD) {
            sync_item_t* item = &g_sync_queue[g_queue_head];
            if (item->data == NULL || item->len <= 0 || item->len > 8192) {
                printf("无效同步数据：data=%p, len=%d\n", item->data, item->len);
                kvs_free(item->data);
                item->data = NULL;
                g_queue_head = (g_queue_head + 1) % SYNC_QUEUE_MAX;
                continue;
            }

            // 关键：判断当前item的长度是否超过缓冲区剩余空间
            if (batch_len + item->len > sizeof(batch_buf)) {
                printf("缓冲区剩余空间不足，停止取数据（已攒%d条）\n", batch_count);
                break; // 不再取数据，避免溢出
            }

            // 完整复制数据（无截断）
            memcpy(batch_buf + batch_len, item->data, item->len);
            batch_len += item->len;
            batch_count++;

            kvs_free(item->data);
            item->data = NULL;
            g_queue_head = (g_queue_head + 1) % SYNC_QUEUE_MAX;
        }

        pthread_cond_signal(&g_queue_cond);
        pthread_mutex_unlock(&g_queue_mutex);

send_batch:
        // 满足以下任一条件才发送：
        // 1. 攒够200条  2. 缓冲区满  3. 队列空且有数据（超时）
        if (batch_count >= BATCH_THRESHOLD || batch_len >= sizeof(batch_buf) || 
            (batch_count > 0 && g_queue_head == g_queue_tail)) {
            
            // printf("d\n"); // 调试：触发发送
            if(batch_len > 0 && g_slave_connected == 1 && g_slave_conn_fd > 0) {
                // 发送前先检查fd是否有效（修复从机断连问题）
                int err = 0;
                socklen_t err_len = sizeof(err);
                getsockopt(g_slave_conn_fd, SOL_SOCKET, SO_ERROR, &err, &err_len);
                if (err != 0) {
                    printf("从机连接异常，fd=%d, err=%d\n", g_slave_conn_fd, err);
                    g_slave_connected = 0;
                } else {
                    ssize_t sent_len = send(g_slave_conn_fd, batch_buf, batch_len, MSG_NOSIGNAL);
                    if(sent_len == batch_len) {
                        char recv_buf[128] = {0};
                        struct timeval tv = {1, 0};
                        setsockopt(g_slave_conn_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                        ssize_t recv_len = recv(g_slave_conn_fd, recv_buf, sizeof(recv_buf)-1, 0);
                        // if(recv_len > 0 && strcmp(recv_buf, "BATCH_OK\r\n") == 0) {
                        //     // printf("批量同步成功: %d条数据，总长度%d字节\n", batch_count, batch_len);
                        // }else {
                        //     printf("批量同步失败: 从机响应异常(%s)或超时\n", recv_buf);
                        // }
                    }else {
                        printf("批量同步失败：发送%zd/%d字节\n", sent_len, batch_len);
                        g_slave_connected = 0;
                    }
                }
            }

            // 重置批量缓冲区
            memset(batch_buf, 0, sizeof(batch_buf));
            batch_len = 0;
            batch_count = 0;
        }

        usleep(1000);
    }
    return NULL;
}

// 等待同步队列清空
int wait_sync_complate(int timeout) {
    struct timeval start, end;
    gettimeofday(&start, NULL);

    pthread_mutex_lock(&g_queue_mutex);

    while (!g_sync_complate) {
        // 超时判断
        gettimeofday(&end, NULL);
        int used_ms = ((end.tv_sec - start.tv_sec)) * 1000 + (end.tv_usec - start.tv_usec) / 1000;
        if(used_ms > timeout) {
            pthread_mutex_unlock(&g_queue_mutex);
            return -1; // 超时退出
        } 
        pthread_cond_wait(&g_queue_cond, &g_queue_mutex); // 唤醒同步线程
    }
    pthread_mutex_unlock(&g_queue_mutex);
    return 0;
}

/**
 * @brief 握手协议解析与校验
 */
int handshake_parse(int fd, const char *buff, size_t len, ConnectionCtx_t *ctx) {
    if (len != sizeof(handshake_hander_t)) return -1;

    handshake_hander_t hdr;
    memcpy(&hdr, buff, len);

    // 网络字节序 -> 主机字节序
    hdr.magic     = ntohs(hdr.magic);
    hdr.version   = ntohs(hdr.version);
    hdr.conn_type = ntohs(hdr.conn_type);
    hdr.reserved  = ntohs(hdr.reserved);

    // 协议合法性校验
    if (hdr.magic != KVS_HANDSHAKE_MAGIC) {
        printf("fd=%d: 魔数校验失败\n", fd);
        return -1;
    }
    if (hdr.conn_type != CONN_TYPE_CLIENT && hdr.conn_type != CONN_TYPE_SLAVE) {
        printf("fd=%d: 连接类型非法\n", fd);
        return -1;
    }

    // 更新全局上下文（指针直接修改，生效）
    ctx->type = hdr.conn_type;
    ctx->state = CONN_STATE_AUTHENTICATED;
    printf("fd=%d: 握手成功，类型=%s\n", fd,
            ctx->type == CONN_TYPE_CLIENT ? "客户端" : "从机");
    // 从机握手成功，注册连接
    if (ctx->type == CONN_TYPE_SLAVE) {
        slave_register(fd);
    }

    // 测试用
    // char test_buff[] = "RSET shi 22";
    // sync_data_to_slaves(test_buff, strlen(test_buff));

    // shutdown(fd, SHUT_RD); // 关闭读方向
    return 0;
}

/**
 * @brief 同步数据网络协程：仅维护长连接、处理心跳，不执行业务逻辑
 * 只需要保持连接就可以了，如果断开连接那么close(fd)
 */
void slave_network_routine(void *arg) {
    reader_arg_t* fd_ptr = (reader_arg_t*)arg;
    int fd = fd_ptr->cli_fd;
    kvs_free(arg);

    char buffer[RECV_BUFFER_SIZE];
    // 空闲计数：控制无数据时的调度频率，数值越大，调度越少
    int idle_counter = 0;
    // 阈值：连续N次无数据后，才执行一次yield，大幅降低调度频率
    const int IDLE_THRESHOLD = 20;

    while (1) {
        ssize_t ret = recv(fd, buffer, RECV_BUFFER_SIZE, MSG_DONTWAIT);
        
        if (ret > 0) {
            // 收到数据，重置计数器，恢复正常调度
            idle_counter = 0;
        } else if (ret < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                // 关键优化：累计空闲次数，达到阈值再让出CPU
                idle_counter++;
                if (idle_counter >= IDLE_THRESHOLD) {
                    // 单次yield即可，禁止连续yield
                    nty_coroutine_yield(nty_schedule);
                    idle_counter = 0;
                }
                // 直接继续循环，不额外让出调度
                continue;
            }
            // 真实网络异常
            perror("slave recv error");
            break;
        } else {
            // 对端关闭连接
            printf("fd=%d: 从机断开连接\n", fd);
            break;
        }

        // 仅在收到数据时，执行一次标准让出
        nty_coroutine_yield(nty_schedule);
    }

    conn_close(fd);
}

// 接收客户端数据并进行业务处理
void client_routine(int fd) {
    char buffer[RECV_BUFFER_SIZE];
    char response[RECV_BUFFER_SIZE];
    while (1) {
        // 非阻塞recv
        ssize_t ret = recv(fd, buffer, RECV_BUFFER_SIZE, MSG_DONTWAIT);
        if (ret > 0) {
            // printf("recv: fd=%d, 长度=%zd, 数据=%.*s\n", fd, ret, (int)ret, buffer);
        }
        if (ret < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                // 无数据必让出
                nty_coroutine_yield(nty_schedule);
                continue;
            }
            perror("client recv error");
            break;
        }
        if (ret == 0) {
            printf("fd=%d: 客户端断开连接\n", fd);
            break;
        }

        // 业务处理
        if (kvs_handler) {
            // printf("业务执行\n");
            // send(fd, "OK\r\n", sizeof("OK\r\n"), 0);
            int resp_len = kvs_handler(buffer, ret, response); // 业务执行
            send(fd, response, resp_len, MSG_DONTWAIT);
        }
        // 每次循环必让出
        nty_coroutine_yield(nty_schedule);
    }
}


#if 0
/**
 * @brief 客户端/从机读写协程：握手 + 业务分流
 */
void host_server_reader(void *arg) {
    reader_arg_t* arg_ptr = (reader_arg_t*)arg;
    int fd = arg_ptr->cli_fd;
    free(arg_ptr);  // 释放入参内存
    printf("开始握手 fd = %d\n", fd);

    ConnectionCtx_t *ctx = &g_conn_pool[fd];
    char handshake_buff[sizeof(handshake_hander_t)] = {0};
    size_t recv_len = 0;

    // 循环接收完整握手包（处理TCP半包）
    while (recv_len < sizeof(handshake_hander_t)) {
        // 超时判断
        if (time(NULL) > ctx->handshaking_deadline) {
            printf("fd=%d: 握手超时\n", fd);
            goto exit_err;
        }

        // 协程异步接收，无数据时自动调度
        ssize_t ret = recv(fd, handshake_buff + recv_len,
                           sizeof(handshake_hander_t) - recv_len, MSG_DONTWAIT);
        if (ret < 0) {
            // 无数据：让出协程，继续等待
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                nty_coroutine_yield(nty_schedule);
                continue;
            }
            goto exit_err;
        }
        if (ret == 0) { // 对端关闭
            goto exit_err;
        }

        recv_len += ret;
    }
    printf("校验 fd = %d\n", fd);
    // 握手校验
    if (handshake_parse(fd, handshake_buff, recv_len, ctx) != 0) {
        goto exit_err;
    }

    // 核心分流：客户端/从机执行不同逻辑
    if (ctx->type == CONN_TYPE_SLAVE) {
        // 关键：堆内存分配fd，跨协程传递（栈内存会失效，禁止用栈变量）
        reader_arg_t *fd_ptr = (reader_arg_t*)kvs_malloc(sizeof(reader_arg_t));
        fd_ptr->cli_fd = fd;

        // 创建独立协程，托管从机长连接保活逻辑
        nty_coroutine_create(nty_schedule, slave_network_routine, fd_ptr);

        // 当前协程任务完成，直接退出，释放调度资源
        return;
    } else if (ctx->type == CONN_TYPE_CLIENT) {
        // 客户端逻辑保持不变：同步执行业务处理
        client_routine(fd);
    }

    return;

exit_err:
    printf("业务逻辑退出 fd = %d\n", fd);
    conn_close(fd);
}

#endif

// 主机事件处理
void host_server_reader(void* arg) {
    reader_arg_t *arg_ptr = (reader_arg_t*)arg;
    int fd = arg_ptr->cli_fd;
    free(arg_ptr);
    int ret = 0;

    while (1) {
        char buf[1024] = {0};
        // 非阻塞recv，无数据时返回EAGAIN
        ret = recv(fd, buf, 1024, 0); // 设为非阻塞recv
        if (ret > 0) {
            char response[1024] = {0};
            if(strcmp(buf, "WAIT_SYNC\r\n") == 0) {
                // 等待同步信号的触发
                int sync_ret = wait_sync_complate(60000);
                if(sync_ret == 0) {
                    strcpy(response, "SYNC_DONE\r\n");
                }else {
                    strcpy(response, "SYNC_TIMEOUT\r\n");
                }
                // 发送响应
                send(fd, response, strlen(response), MSG_DONTWAIT);
                continue;
            }
            // printf("recv: fd = %d, %.*s\n", fd, ret, buf); // 按实际长度打印
            int slength = kvs_handler(buf, ret, response); // 执行业务逻辑

            ret = send(fd, response, slength, MSG_DONTWAIT);
            // if (ret > 0) {
            //     printf("send: fd = %d, %s\n", fd, response);
            // }
            if (ret == -1) {
                close(fd);
                break;
            }
        } else if (ret == 0) {
            // 客户端关闭连接
            close(fd);
            break;
        } else {
            // 无数据时yield，让出CPU给其他协程
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                nty_coroutine_yield(nty_schedule);
                continue;
            }
            // 其他错误，关闭fd
            close(fd);
            break;
        }
        nty_coroutine_yield(nty_schedule);
    }
}

// 主机服务器主协程：监听端口+处理连接事件
void host_server(void* arg) {
    unsigned short port = *(unsigned short*)arg;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if(fd < 0) {
        printf("socket fail");
        return;
    }

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    struct sockaddr_in local, remote;
    local.sin_family = AF_INET;
    local.sin_port = htons(port);
    local.sin_addr.s_addr = INADDR_ANY;
    bind(fd, (struct sockaddr*)&local, sizeof(struct sockaddr_in));

    listen(fd, 20);
    // printf("监听端口连接 fd = %d\n", fd);

    // 监听连接事件
    while (1) {
        socklen_t len = sizeof(struct sockaddr_in);
        // 非阻塞accept，无连接时返回EAGAIN
        int cli_fd = accept(fd, (struct sockaddr*)&remote, &len);
        // printf("accept get fd = %d\n", cli_fd);

        if (cli_fd < 0) {
            // 无连接时yield，让出CPU给子协程
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                // printf("[调度] 监听协程：无新连接，让出CPU\n");
                nty_coroutine_yield(nty_schedule);
                continue;
            }
            perror("accept fail");
            continue;
        }

        // 客户端fd也设为非阻塞
        int flags = fcntl(cli_fd, F_GETFL, 0);
        fcntl(cli_fd, F_SETFL, flags | O_NONBLOCK);
        
        // 创建子协程
        reader_arg_t *arg_ptr = (reader_arg_t*)kvs_malloc(sizeof(reader_arg_t));
        arg_ptr->cli_fd = cli_fd;
        // printf("fd = %d\n", cli_fd);
        
        // printf("创建子协程\n");
        int ret = nty_coroutine_create(nty_schedule, host_server_reader, arg_ptr);
        if (ret < 0) {
            printf("子协程创建失败\n");
            free(arg_ptr);
            conn_close(cli_fd);
            continue;
        }
        // 创建子协程后，立即yield，让子协程获得执行机会
        nty_coroutine_yield(nty_schedule);
    }
}

// 主机监听从机线程
static void* slave_listen_thread(void* arg) {
    unsigned short listen_port = *(unsigned short*)arg;
    free(arg); // 释放传参的内存

    // 1. 创建监听socket（阻塞模式）
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        perror("从机监听线程：创建监听fd失败");
        pthread_exit(NULL);
    }

    // 2. 设置端口复用（避免重启时端口占用）
    int reuse = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    // 3. 绑定监听地址和端口
    struct sockaddr_in host_addr;
    memset(&host_addr, 0, sizeof(host_addr));
    host_addr.sin_family = AF_INET;
    host_addr.sin_addr.s_addr = htonl(INADDR_ANY); // 监听所有网卡
    host_addr.sin_port = htons(listen_port);
    if (bind(listen_fd, (struct sockaddr*)&host_addr, sizeof(host_addr)) < 0) {
        perror("从机监听线程：绑定端口失败");
        close(listen_fd);
        pthread_exit(NULL);
    }

    // 4. 开始监听（只接受1个从机连接，一主一从）
    if (listen(listen_fd, 1) < 0) {
        perror("从机监听线程：监听失败");
        close(listen_fd);
        pthread_exit(NULL);
    }
    // printf("从机监听线程启动：监听端口%d，等待从机主动连接...\n", listen_port);

    // 5. 阻塞等待从机连接（一主一从，只接受一个连接）
    struct sockaddr_in slave_addr;
    socklen_t slave_addr_len = sizeof(slave_addr);
    int slave_fd = accept(listen_fd, (struct sockaddr*)&slave_addr, &slave_addr_len);
    if (slave_fd < 0) {
        perror("从机监听线程：accept失败");
        close(listen_fd);
        pthread_exit(NULL);
    }
    close(listen_fd); // 监听完成，关闭监听fd

    // 6. 配置TCP内核心跳（保活，无需用户态处理）
    int keepalive = 1;
    int keepidle = 120;    // 30秒空闲后开始探测
    int keepinterval = 10; // 探测间隔5秒
    int keepcount = 5;    // 3次探测无响应则断连
    setsockopt(slave_fd, SOL_SOCKET, SO_KEEPALIVE, &keepalive, sizeof(keepalive));
    setsockopt(slave_fd, IPPROTO_TCP, TCP_KEEPIDLE, &keepidle, sizeof(keepidle));
    setsockopt(slave_fd, IPPROTO_TCP, TCP_KEEPINTVL, &keepinterval, sizeof(keepinterval));
    setsockopt(slave_fd, IPPROTO_TCP, TCP_KEEPCNT, &keepcount, sizeof(keepcount));

    // 7. 初始化全局fd（协程只读，此处只写一次，无并发）
    g_slave_conn_fd = slave_fd;
    g_slave_connected = 1;
    // printf("从机监听线程：从机<%s:%d>主动连接成功，全局fd=%d\n",
    //        inet_ntoa(slave_addr.sin_addr), ntohs(slave_addr.sin_port), slave_fd);

    // 8. 线程不退出：持续监控连接状态（断连后自动重监听）
    fd_set rfd;
    char buff[1];
    int is_disconnect = 0;
    while (!is_disconnect) {
        FD_ZERO(&rfd);
        FD_SET(slave_fd, &rfd);
        struct timeval tv = {10, 0};

        int ret = select(slave_fd + 1, &rfd, NULL, NULL, &tv);
        if (ret < 0) {
            perror("主机select失败");
            is_disconnect = 1;
            break;
        } else if (ret == 0) {
            continue; // 超时，连接正常
        }

        // ret = read(slave_fd, buff, sizeof(buff));
        if (ret == 0) {
            printf("从机主动关闭连接，fd=%d\n", slave_fd);
            is_disconnect = 1;
        } else if (ret < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            perror("主机read从机fd错误");
            is_disconnect = 1;
        }
    }


    pthread_exit(NULL);
}

// 启动协程主机服务器
int host_ntyco_start(unsigned short port, msg_handler handler) {
    kvs_handler = handler;

    // 分配监听端口参数（线程传参需堆内存，避免栈销毁）
    unsigned short *listen_port = malloc(sizeof(unsigned short));
    *listen_port = SLAVE_LISTEN_PORT; // 从机连接的专用端口（和业务端口区分）

    pthread_t listen_tid;
    int ret = pthread_create(&listen_tid, NULL, slave_listen_thread, listen_port);
    if (ret != 0) {
        printf("创建从机监听线程失败！\n");
        free(listen_port);
        return -1;
    }
    pthread_detach(listen_tid); // 分离线程，无需主线程等待

    // 创建同步线程
    pthread_t sync_thread_tid;
    int sync_thread_ret = pthread_create(&sync_thread_tid, NULL, batch_sync_coroutine, NULL);
    if(sync_thread_ret != 0) {
        printf("同步线程创建失败！\n");
        return -1;
    }
    pthread_detach(sync_thread_tid);

    // 创建调度器
    nty_schedule = nty_schedule_create();
    if (nty_schedule == NULL) {
        printf("创建调度器失败！\n");
        return -1;
    }

    // 创建服务器协程
    int coro_ret = nty_coroutine_create(nty_schedule, host_server, &port);
    if (coro_ret < 0) {
        printf("创建服务器协程失败！\n");
        nty_schedule_destroy(nty_schedule);
        return -1;
    }

    // 启动调度器
    nty_schedule_run(nty_schedule);

    // 销毁调度器（实际不会执行）
    nty_schedule_destroy(nty_schedule);
    return 0;
}












// ================= 从机模块 =================

static int g_host_conn_fd = -1;        // 从机连接主机的fd
static int g_host_connected = 0;       // 主机连接状态
static pthread_mutex_t g_host_mutex = PTHREAD_MUTEX_INITIALIZER; // 保护fd赋值

char host_ip[] = "192.168.232.140";    // 主机IP
unsigned short host_port = 8080;       // 主机独立监听端口（从机连接的端口）

#if 0
// 连接主机
int slave_connect_to_host(void) {
    // 创建TCP套接字
    int host_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (host_fd < 0) {
        perror("socket create failed");
        return -1;
    }

    // TCP内核层心跳保活配置
    int keepalive = 1;
    setsockopt(host_fd, SOL_SOCKET, SO_KEEPALIVE, &keepalive, sizeof(keepalive));

    int keepidle = 30;    // 空闲30秒后发送首个探测包
    setsockopt(host_fd, IPPROTO_TCP, TCP_KEEPIDLE, &keepidle, sizeof(keepidle));

    int keepintvl = 5;    // 探测包发送间隔5秒
    setsockopt(host_fd, IPPROTO_TCP, TCP_KEEPINTVL, &keepintvl, sizeof(keepintvl));

    int keepcnt = 3;      // 最多重试3次
    setsockopt(host_fd, IPPROTO_TCP, TCP_KEEPCNT, &keepcnt, sizeof(keepcnt));

    // 设置套接字为非阻塞模式
    int flags = fcntl(host_fd, F_GETFL, 0);
    if (flags < 0) {
        perror("fcntl get flags failed");
        close(host_fd);
        return -1;
    }
    if (fcntl(host_fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        perror("fcntl set nonblock failed");
        close(host_fd);
        return -1;
    }

    // 填充服务器地址结构 + IP字符串转换（核心逻辑）
    struct sockaddr_in host_addr;
    memset(&host_addr, 0, sizeof(host_addr));
    host_addr.sin_family = AF_INET;
    host_addr.sin_port = htons(host_port);  // 端口转换为网络字节序

    // 点分十进制IP → 网络字节序二进制地址
    if (inet_pton(AF_INET, host_ip, &host_addr.sin_addr) != 1) {
        perror("ip address convert failed");
        close(host_fd);
        return -1;
    }

    // 发起连接
    int ret = connect(host_fd, (struct sockaddr*)&host_addr, sizeof(host_addr));
    if (ret < 0 && errno != EINPROGRESS) {
        perror("connect failed");
        close(host_fd);
        return -1;
    }

    // 等待连接可写
    if (ret < 0 && errno == EINPROGRESS) {
        fd_set wfds;
        struct timeval tv = {3, 0};  // 3秒连接超时
        FD_ZERO(&wfds);
        FD_SET(host_fd, &wfds);

        // 等待socket可写 = TCP连接建立完成
        int sel_ret = select(host_fd + 1, NULL, &wfds, NULL, &tv);
        if (sel_ret <= 0) {
            perror("connect timeout");
            close(host_fd);
            return -1;
        }

        // 校验连接是否真的成功
        int socket_err = 0;
        socklen_t err_len = sizeof(socket_err);
        getsockopt(host_fd, SOL_SOCKET, SO_ERROR, &socket_err, &err_len);
        if (socket_err != 0) {
            printf("connect refused, err:%d\n", socket_err);
            close(host_fd);
            return -1;
        }
    }

    // 连接建立，发起握手请求
    handshake_hander_t headPack;
    headPack.magic     = htons(KVS_HANDSHAKE_MAGIC); 
    headPack.conn_type = htons(CONN_TYPE_SLAVE);
    headPack.version   = htons(0);
    headPack.reserved  = htons(0);

    size_t total_send = 0;
    const size_t pkt_len = sizeof(headPack);
    while (total_send < pkt_len) {
        ssize_t send_ret = send(host_fd, (char*)&headPack + total_send, pkt_len - total_send, 0);
        if (send_ret > 0) {
            total_send += send_ret;
            continue;
        }
        // 非阻塞临时不可写，让出协程后重试
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            nty_coroutine_yield(nty_schedule);
            continue;
        }
        // 发送失败，关闭连接
        perror("send handshake failed");
        close(host_fd);
        return -1;
    }

    printf("连接主机成功，握手包已发送\n");
    // 握手完成后再关闭写方向（原有逻辑）
    // shutdown(host_fd, SHUT_WR);
    return host_fd;
}
#endif

static void* coro_schedule_thread(void* arg) {
    nty_schedule_t *schedule = (nty_schedule_t*)arg;
    // 启动调度器（阻塞运行）
    nty_schedule_run(schedule);
    return NULL;
}

// 协程函数：处理客户端读写
void slave_server_reader(void *arg) {
    reader_arg_t *arg_ptr = (reader_arg_t*)arg;
    int fd = arg_ptr->cli_fd;
    kvs_free(arg_ptr);
    int ret = 0;

    // printf("处理客户端\n");

    while (1) {
        char buf[1024] = {0};
        // 非阻塞recv，无数据时返回EAGAIN
        ret = recv(fd, buf, 1024, MSG_DONTWAIT); // 设为非阻塞recv
        if (ret > 0) {
            // printf("recv: fd = %d, %.*s\n", fd, ret, buf); // 按实际长度打印
            char response[1024] = {0};
            int slength = kvs_handler(buf, ret, response); // 执行业务逻辑
            // printf("send: fd = %d, %.*s\n", fd, slength, response);
            send(fd, response, slength, MSG_DONTWAIT);
        } else if (ret == 0) {
            // 客户端关闭连接
            close(fd);
            break;
        } else {
            // 无数据时yield，让出CPU给其他协程
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                // 这里根据调度器归属选择yield的目标
                nty_schedule_t *cur_schedule = (fd == g_host_conn_fd) ? host_nty_schedule : nty_schedule;
                if (cur_schedule) nty_coroutine_yield(cur_schedule);
                continue;
            }
            // 其他错误，关闭fd
            close(fd);
            break;
        }
        // 同样区分调度器
        nty_schedule_t *cur_schedule = (fd == g_host_conn_fd) ? host_nty_schedule : nty_schedule;
        if (cur_schedule) nty_coroutine_yield(cur_schedule);
    }
}

// 从机服务器主协程
void slave_server(void* arg) {
    unsigned short port = *(unsigned short*)arg;

    // 加判空（避免调度器未初始化）
    if (nty_schedule == NULL) {
        printf("主协程：调度器未初始化\n");
        return;
    }

    // 创建非阻塞监听fd
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (fd < 0) {
        perror("socket fail");
        return;
    }

    // 端口复用
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in local, remote;
    local.sin_family = AF_INET;
    local.sin_port = htons(port);
    local.sin_addr.s_addr = INADDR_ANY;
    bind(fd, (struct sockaddr*)&local, sizeof(struct sockaddr_in));

    listen(fd, 20);
    //printf("listen port : %d\n", port);

    while (1) {
        socklen_t len = sizeof(struct sockaddr_in);
        // 非阻塞accept，无连接时返回EAGAIN
        int cli_fd = accept(fd, (struct sockaddr*)&remote, &len);
        if (cli_fd < 0) {
            // 无连接时yield，让出CPU给子协程
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                nty_coroutine_yield(nty_schedule);
                // sleep(1); // 已注释，保留你的修改
                continue;
            }
            perror("accept fail");
            continue;
        }

        // printf("客户端连接fd = %d\n", cli_fd);
        // 客户端fd也设为非阻塞
        int flags = fcntl(cli_fd, F_GETFL, 0);
        fcntl(cli_fd, F_SETFL, flags | O_NONBLOCK);

        // 创建子协程
        reader_arg_t *arg_ptr = (reader_arg_t*)kvs_malloc(sizeof(reader_arg_t));
        arg_ptr->cli_fd = cli_fd;

        // printf("创建客户端读写协程\n");
        int ret = nty_coroutine_create(nty_schedule, slave_server_reader, arg_ptr);
        if (ret < 0) {
            free(arg_ptr);
            close(cli_fd);
            continue;
        }
        nty_coroutine_yield(nty_schedule);
    }
}

// 从机连接的累计缓冲区结构体
typedef struct {
    int fd;
    char recv_buf[16384]; // 增大缓冲区到8K，容纳更多批量数据
    int buf_len;         // 缓冲区中有效数据长度
} slave_conn_buf_t;

void recv_and_process_host_sync(void* arg) {
    reader_arg_t *arg_ptr = (reader_arg_t*)arg;
    int fd = arg_ptr->cli_fd;
    kvs_free(arg_ptr);
    int ret = 0;

    // 初始化累计缓冲区（增大到16K，避免溢出）
    slave_conn_buf_t *conn_buf = kvs_malloc(sizeof(slave_conn_buf_t));
    if (!conn_buf) {
        close(fd);
        return;
    }
    conn_buf->fd = fd;
    conn_buf->buf_len = 0;
    memset(conn_buf->recv_buf, 0, sizeof(conn_buf->recv_buf));

    while (1) {
        char temp_buf[4096] = {0};
        ret = recv(fd, temp_buf, sizeof(temp_buf), MSG_DONTWAIT);
        
        if (ret > 0) {
            // 严格限制缓冲区大小，避免溢出
            if (conn_buf->buf_len + ret > sizeof(conn_buf->recv_buf)) {
                printf("从机fd=%d接收缓冲区溢出，清空重置\n", fd);
                conn_buf->buf_len = 0;
                memset(conn_buf->recv_buf, 0, sizeof(conn_buf->recv_buf));
                continue;
            }
            memcpy(conn_buf->recv_buf + conn_buf->buf_len, temp_buf, ret);
            conn_buf->buf_len += ret;

            // 拆包时跳过无效数据（无\r\n的截断数据）
            char *pos = NULL;
            int process_count = 0; // 限制单次处理条数，避免死循环
            while ((pos = strstr(conn_buf->recv_buf, "\r\n")) != NULL && process_count < 1000) {
                process_count++;
                int cmd_len = pos - conn_buf->recv_buf;
                if (cmd_len > 0) {
                    // 过滤明显无效的指令（长度过短，比如只有"V"）
                    if (cmd_len < 5) { // 最小有效指令如"RSET a b"至少5字符
                        printf("从机fd=%d跳过无效短指令：%.*s\n", fd, cmd_len, conn_buf->recv_buf);
                    } else {
                        char response[128] = {0};
                        int slength = kvs_handler(conn_buf->recv_buf, cmd_len, response);
                        (void)slength;
                        // printf("从机处理指令：%.*s\n", cmd_len, conn_buf->recv_buf); // 打印完整指令，验证序号
                    }
                }

                // 移动缓冲区，处理剩余数据
                int remain_len = conn_buf->buf_len - (pos - conn_buf->recv_buf + 2);
                if (remain_len > 0) {
                    memmove(conn_buf->recv_buf, pos + 2, remain_len);
                }
                conn_buf->buf_len = remain_len;
                memset(conn_buf->recv_buf + remain_len, 0, sizeof(conn_buf->recv_buf) - remain_len);
            }

            // ========== 修复3：无完整指令时，超时清空无效数据 ==========
            if (pos == NULL && conn_buf->buf_len > 0) {
                static long long last_clean_time = 0;
                long long now = time(NULL);
                // 超过5秒无完整指令，清空缓冲区（处理残留的截断数据）
                if (now - last_clean_time > 5) {
                    // printf("从机fd=%d缓冲区残留无效数据，清空（长度%d）\n", fd, conn_buf->buf_len);
                    conn_buf->buf_len = 0;
                    memset(conn_buf->recv_buf, 0, sizeof(conn_buf->recv_buf));
                    last_clean_time = now;
                }
            }

            // 所有指令处理完成后返回BATCH_OK
            if (conn_buf->buf_len == 0) {
                char send_buf[16] = "BATCH_OK\r\n";
                int send_len = strlen(send_buf);
                ret = send(fd, send_buf, send_len, 0);
                // if (ret != send_len) {
                //     printf("从机fd=%d发送BATCH_OK失败\n", fd);
                // } else {
                //     printf("从机批量处理完成，返回BATCH_OK（共处理%d条）\n", process_count);
                // }
            }

        } else if (ret == 0) {
            printf("主机fd=%d关闭连接\n", fd);
            break;
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                nty_schedule_t *cur_schedule = (fd == g_host_conn_fd) ? host_nty_schedule : nty_schedule;
                if (cur_schedule) nty_coroutine_yield(cur_schedule);
                continue;
            }
            perror("从机recv错误");
            break;
        }

        nty_schedule_t *cur_schedule = (fd == g_host_conn_fd) ? host_nty_schedule : nty_schedule;
        if (cur_schedule) nty_coroutine_yield(cur_schedule);
    }

    kvs_free(conn_buf);
    close(fd);
}

// 从机连接主机
static void* slave_connect_host_thread(void* arg) {
    (void)arg; // 无参数
    struct sockaddr_in host_addr;
    memset(&host_addr, 0, sizeof(host_addr));
    host_addr.sin_family = AF_INET;
    host_addr.sin_port = htons(host_port);
    inet_pton(AF_INET, host_ip, &host_addr.sin_addr);

    // 初始化主机独立调度器
    host_nty_schedule = nty_schedule_create();
    if (host_nty_schedule == NULL) {
        printf("主机协程调度器创建失败！\n");
        return NULL;
    }
    // 启动主机调度器线程
    pthread_t host_coro_thread;
    int ret = pthread_create(&host_coro_thread, NULL, coro_schedule_thread, host_nty_schedule);
    if (ret != 0) {
        printf("主机调度器线程创建失败！错误码=%d\n", ret);
        nty_schedule_destroy(host_nty_schedule);
        host_nty_schedule = NULL;
        return NULL;
    }
    pthread_detach(host_coro_thread); // 分离线程，避免内存泄漏
    // printf("主机调度器线程启动成功\n");

    // 记录唯一监听协程id
    uint64_t host_fiber_id = 0;

    while (1) {
        // 跳过已连接状态
        pthread_mutex_lock(&g_host_mutex);
        if (g_host_connected && g_host_conn_fd >= 0) {
            pthread_mutex_unlock(&g_host_mutex);
            // 连接没有问题，切换到监听协程中工作
            printf("调度到协程号为 %ld\n", host_fiber_id);
            nty_coroutine_resume(host_nty_schedule, host_fiber_id);
            continue;
        }
        pthread_mutex_unlock(&g_host_mutex);

        // 1. 创建连接fd（阻塞模式，确保连接成功）
        int host_fd = socket(AF_INET, SOCK_STREAM, 0);
        if (host_fd < 0) {
            perror("创建主机连接fd失败");
            sleep(3); // 失败后3秒重试
            continue;
        }

        // 2. 主动连接主机
        printf("从机尝试连接主机 %s:%d...\n", host_ip, host_port);
        int ret = connect(host_fd, (struct sockaddr*)&host_addr, sizeof(host_addr));
        if (ret < 0) {
            perror("连接主机失败");
            close(host_fd);
            sleep(3); // 连接失败，3秒重试
            continue;
        }

        // 3. 连接成功：设为非阻塞（和客户端fd一致）
        int flags = fcntl(host_fd, F_GETFL, 0);
        fcntl(host_fd, F_SETFL, flags | O_NONBLOCK);

        // 4. 配置TCP心跳（保活，防止断连）
        int keepalive = 1;
        int keepidle = 120;    // 30秒空闲后开始探测
        int keepinterval = 10; // 探测间隔5秒
        int keepcount = 5;    // 3次探测无响应则断连
        setsockopt(host_fd, SOL_SOCKET, SO_KEEPALIVE, &keepalive, sizeof(keepalive));
        setsockopt(host_fd, IPPROTO_TCP, TCP_KEEPIDLE, &keepidle, sizeof(keepidle));
        setsockopt(host_fd, IPPROTO_TCP, TCP_KEEPINTVL, &keepinterval, sizeof(keepinterval));
        setsockopt(host_fd, IPPROTO_TCP, TCP_KEEPCNT, &keepcount, sizeof(keepcount));

        // 5. 更新全局fd，标记连接成功
        pthread_mutex_lock(&g_host_mutex);
        if (g_host_conn_fd >= 0) close(g_host_conn_fd);
        g_host_conn_fd = host_fd;
        g_host_connected = 1;
        pthread_mutex_unlock(&g_host_mutex);

        // 6. 创建主机协程：用主机独立调度器
        reader_arg_t *arg_ptr = (reader_arg_t*)malloc(sizeof(reader_arg_t));
        arg_ptr->cli_fd = host_fd;
        // printf("创建主机数据同步处理协程\n");
        ret = nty_coroutine_create(host_nty_schedule, recv_and_process_host_sync, arg_ptr);
        if (ret < 0) {
            printf("创建主机连接协程失败\n");
            free(arg_ptr);
            close(host_fd);
            pthread_mutex_lock(&g_host_mutex);
            g_host_connected = 0;
            g_host_conn_fd = -1;
            pthread_mutex_unlock(&g_host_mutex);
            sleep(3);
            continue;
        }
        host_fiber_id = ret;
        // printf("主机协程号 %ld\n", host_fiber_id);
        nty_coroutine_resume(host_nty_schedule, host_fiber_id);
        // 用select监听fd的读事件，超时10秒，避免无数据误判
        fd_set rfd;
        char buff[1];
        int is_disconnect = 0;
        // 把while改成for，限制单次循环，避免卡死
        for (; !is_disconnect; usleep(10000)) { // 每次循环休眠10ms，给resume留时间
            FD_ZERO(&rfd);
            FD_SET(host_fd, &rfd);
            struct timeval tv = {0, 500000}; // 超时500ms，非阻塞

            ret = select(host_fd + 1, &rfd, NULL, NULL, &tv);
            if (ret < 0) {
                perror("select失败");
                is_disconnect = 1;
                break;
            } else if (ret == 0) {
                // 超时：执行resume，唤醒主机协程处理数据
                if (host_fiber_id > 0) {
                    // printf("select超时，唤醒主机协程 %ld 处理数据\n", host_fiber_id);
                    nty_coroutine_resume(host_nty_schedule, host_fiber_id);
                }
                continue;
            }

            // 有读事件：先唤醒协程处理数据，再检查断连（不抢读数据）
            if (host_fiber_id > 0) {
                // printf("主机fd有读事件，唤醒协程 %ld 处理\n", host_fiber_id);
                nty_coroutine_resume(host_nty_schedule, host_fiber_id);
            }

            // 仅检查断连，不读数据
            int err = 0;
            socklen_t err_len = sizeof(err);
            getsockopt(host_fd, SOL_SOCKET, SO_ERROR, &err, &err_len);
            if (err != 0) {
                printf("主机fd=%d连接异常，错误码=%d\n", host_fd, err);
                is_disconnect = 1;
                break;
            }
        }

        // 主机断连后，清理主机协程调度器（可选，不影响核心逻辑）
        pthread_mutex_lock(&g_host_mutex);
        g_host_connected = 0;
        g_host_conn_fd = -1;
        pthread_mutex_unlock(&g_host_mutex);
        close(host_fd);
    }
    return NULL;
}

// 处理客户端连接的协程创建函数
static void* slave_coro_main_thread(void* arg) {
    // arg打包了端口和handler（避免全局变量，更规范）
    typedef struct {
        unsigned short port;
        msg_handler handler;
    } CoroThreadArg_t;
    CoroThreadArg_t* arg_ptr = (CoroThreadArg_t*)arg;
    
    // 1. 绑定handler（保证协程内能调用到业务逻辑）
    kvs_handler = arg_ptr->handler;

    // 2. 创建协程调度器 → 赋值给全局nty_schedule（关键修改）
    nty_schedule = nty_schedule_create(); // 直接用全局变量，不再创建局部schedule
    if (nty_schedule == NULL) {
        printf("独立线程：创建调度器失败！\n");
        free(arg_ptr);
        pthread_exit(NULL);
    }

    // 3. 创建主协程（slave_server）→ 用全局调度器
    int coro_ret = nty_coroutine_create(nty_schedule, slave_server, &(arg_ptr->port));
    if (coro_ret < 0) {
        printf("独立线程：创建主协程失败！\n");
        nty_schedule_destroy(nty_schedule);
        free(arg_ptr);
        pthread_exit(NULL);
    }
    // printf("独立线程：主协程创建成功，开始调度\n");

    // 4. 启动调度器（阻塞运行，直到所有协程退出）
    nty_schedule_run(nty_schedule);

    // 5. 销毁调度器（实际业务中需信号触发退出，此处仅占位）
    nty_schedule_destroy(nty_schedule);
    free(arg_ptr);
    pthread_exit(NULL);
}

// 启动协程从机服务器
int slave_ntyco_start(unsigned short port, msg_handler handler) {
    kvs_handler = handler;

    // 启动独立线程，连接主机
    pthread_t connect_thread;
    // printf("创建监听线程\n");
    int ret = pthread_create(&connect_thread, NULL, slave_connect_host_thread, NULL);
    if(ret != 0) {
        printf("创建连接线程失败\n");
        return -1;
    }
    pthread_detach(connect_thread);

    typedef struct {
        unsigned short port;
        msg_handler handler;
    } CoroThreadArg_t;
    CoroThreadArg_t* coro_arg = malloc(sizeof(CoroThreadArg_t));
    coro_arg->port = port;
    coro_arg->handler = handler;

    // 3. 创建独立线程运行主协程+调度器
    pthread_t coro_main_thread;
    ret = pthread_create(&coro_main_thread, NULL, slave_coro_main_thread, coro_arg);
    if (ret != 0) {
        printf("创建主协程线程失败\n");
        free(coro_arg);
        return -1;
    }
    pthread_detach(coro_main_thread); // 分离线程，避免资源泄漏
    // printf("主协程独立线程启动完成\n");

    // 主线程不退出（等待信号/用户输入）
    while (1) {
        sleep(1); // 主线程保持存活
    }
    
    // 销毁调度器（实际不会执行）
    nty_schedule_destroy(nty_schedule);
    return 0;
}





















// 协程函数：处理客户端读写
void server_reader(void *arg) {
    reader_arg_t *arg_ptr = (reader_arg_t*)arg;
    int fd = arg_ptr->cli_fd;
    free(arg_ptr);
    int ret = 0;

    while (1) {
        char buf[1024] = {0};
        // 非阻塞recv，无数据时返回EAGAIN
        ret = recv(fd, buf, 1024, MSG_DONTWAIT); // 设为非阻塞recv
        if (ret > 0) {
            // printf("recv: fd = %d, %.*s\n", fd, ret, buf); // 按实际长度打印
            char response[1024] = {0};
            int slength = kvs_handler(buf, ret, response); // 执行业务逻辑

            ret = send(fd, response, slength, MSG_DONTWAIT);
            // if (ret > 0) {
            //     printf("send: fd = %d, %s\n", fd, response);
            // }
            if (ret == -1) {
                close(fd);
                break;
            }
        } else if (ret == 0) {
            // 客户端关闭连接
            close(fd);
            break;
        } else {
            // 无数据时yield，让出CPU给其他协程
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                nty_coroutine_yield(nty_schedule);
                continue;
            }
            // 其他错误，关闭fd
            close(fd);
            break;
        }
        nty_coroutine_yield(nty_schedule);
    }
}

// 服务器主协程函数：监听端口+接受连接
void server(void *arg) {
    unsigned short port = *(unsigned short*)arg;

    // 创建非阻塞监听fd
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (fd < 0) {
        perror("socket fail");
        return;
    }

    // 端口复用
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in local, remote;
    local.sin_family = AF_INET;
    local.sin_port = htons(port);
    local.sin_addr.s_addr = INADDR_ANY;
    bind(fd, (struct sockaddr*)&local, sizeof(struct sockaddr_in));

    listen(fd, 20);
    //printf("listen port : %d\n", port);

    while (1) {
        socklen_t len = sizeof(struct sockaddr_in);
        // 非阻塞accept，无连接时返回EAGAIN
        int cli_fd = accept(fd, (struct sockaddr*)&remote, &len);
        if (cli_fd < 0) {
            // 无连接时yield，让出CPU给子协程
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                nty_coroutine_yield(nty_schedule);
                continue;
            }
            perror("accept fail");
            continue;
        }

        // 客户端fd也设为非阻塞
        int flags = fcntl(cli_fd, F_GETFL, 0);
        fcntl(cli_fd, F_SETFL, flags | O_NONBLOCK);

        // 创建子协程
        reader_arg_t *arg_ptr = (reader_arg_t*)malloc(sizeof(reader_arg_t));
        arg_ptr->cli_fd = cli_fd;

        int ret = nty_coroutine_create(nty_schedule, server_reader, arg_ptr);
        if (ret < 0) {
            free(arg_ptr);
            close(cli_fd);
            continue;
        }
    }
}

// 启动协程服务器
int ntyco_start(unsigned short port, msg_handler handler) {
    kvs_handler = handler;
    slave_manager_init();
    // 创建调度器
    nty_schedule = nty_schedule_create();
    if (nty_schedule == NULL) {
        printf("创建调度器失败！\n");
        return -1;
    }

    // 创建服务器协程
    int ret = nty_coroutine_create(nty_schedule, server, &port);
    if (ret < 0) {
        printf("创建服务器协程失败！\n");
        nty_schedule_destroy(nty_schedule);
        return -1;
    }

    // 启动调度器
    nty_schedule_run(nty_schedule);

    // 销毁调度器（实际不会执行）
    nty_schedule_destroy(nty_schedule);
    return 0;
}

void ntyco_sync_send(char *msg, int len) {
    for(int i = 0; i < MAX_CONNECTIONS; i++) {
        if(g_conn_pool[i].fd != -1 && g_conn_pool[i].type == CONN_TYPE_SLAVE) {
            send(g_conn_pool[i].fd, msg, len, 0);
        }
    }
}
void slave_routine(int fd) {
    // TODO: implement slave routine
    // For now, just close or keep open
    // Perhaps wait for sync data
}
