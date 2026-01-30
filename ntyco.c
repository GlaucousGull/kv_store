#include "nty_coroutine.h"
#include <arpa/inet.h>
#include <stdlib.h>  // 用于malloc/free
#include <unistd.h>  // 用于close/recv/send
#include <fcntl.h>   // 新增：设置非阻塞需要
#include <errno.h>   // 新增：处理EAGAIN错误
#include <pthread.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <sys/select.h>

// 全局调度器
static nty_schedule_t *nty_schedule = NULL;

// 定义消息处理器类型
typedef int (*msg_handler)(char *msg, int length, char *response);
static msg_handler kvs_handler;

// 封装客户端fd
typedef struct {
    int cli_fd;  // 客户端fd
} reader_arg_t;


// 1. 网络层内部静态全局变量（仅网络层可见，业务层无法访问，彻底解耦）
static int g_sync_fd = -1;          // 主从长连接fd（仅网络层操作）
static char g_slave_ip[32] = {0};   // 读服IP（内部配置）
static uint16_t g_slave_port = 0;   // 读服端口（内部配置）
static int g_conn_timeout = 3;      // 连接超时时间（秒）
static int g_reconn_interval = 3;   // 重连间隔（秒）

// 2. 同步日志缓存队列（断连时缓存，重连后补发，避免数据丢失）
#define SYNC_QUEUE_MAX 1024         // 队列最大长度（可根据需求调整）
typedef struct {
    char *log;                      // 日志数据
    int len;                        // 数据长度
} sync_log_t;
static sync_log_t g_sync_queue[SYNC_QUEUE_MAX];
static int g_queue_head = 0;        // 队列头
static int g_queue_tail = 0;        // 队列尾
static pthread_mutex_t g_queue_mtx; // 队列互斥锁（协程安全，避免多协程同时操作队列）

// 3. TCP保活设置函数（移至网络层内部，作为静态辅助函数）
static int kvs_set_tcp_keepalive(int sockfd) {
    if (sockfd < 0) return -1;
    int opt = 1;
    if (setsockopt(sockfd, SOL_SOCKET, SO_KEEPALIVE, &opt, sizeof(opt)) < 0) return -1;
    opt = 5;
    if (setsockopt(sockfd, IPPROTO_TCP, TCP_KEEPIDLE, &opt, sizeof(opt)) < 0) return -1;
    opt = 3;
    if (setsockopt(sockfd, IPPROTO_TCP, TCP_KEEPINTVL, &opt, sizeof(opt)) < 0) return -1;
    opt = 10;
    if (setsockopt(sockfd, IPPROTO_TCP, TCP_KEEPCNT, &opt, sizeof(opt)) < 0) return -1;
    return 0;
}

// 4. 网络层内部辅助：创建非阻塞长连接（仅网络层调用）
static int create_persistent_con() {
    if (strlen(g_slave_ip) == 0 || g_slave_port == 0) return -1;
    fprintf(stderr, "network: create_persistent_con try %s:%d\n", g_slave_ip, g_slave_port);
    // 创建非阻塞socket
    int sockfd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    fprintf(stderr, "network: created socket fd=%d\n", sockfd);
    if (sockfd < 0) return -1;
    // 端口复用
    int opt = 1;
    setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    // 初始化地址
    struct sockaddr_in slave_addr;
    memset(&slave_addr, 0, sizeof(slave_addr));
    slave_addr.sin_family = AF_INET;
    slave_addr.sin_port = htons(g_slave_port);
    slave_addr.sin_addr.s_addr = inet_addr(g_slave_ip);
    if (slave_addr.sin_addr.s_addr == INADDR_NONE) {
        close(sockfd);
        return -1;
    }
    // 非阻塞connect
    int ret = connect(sockfd, (struct sockaddr*)&slave_addr, sizeof(slave_addr));
    // printf("长连接建立%d\n", ret);
    if (ret < 0) {
        fprintf(stderr, "network: connect returned %d, errno=%d (%s)\n", ret, errno, strerror(errno));
    }
    if (ret == 0) goto CONN_SUCCESS;
    if (errno != EINPROGRESS) {
        close(sockfd);
        return -1;
    }
    // 检测连接超时
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(sockfd, &wfds);
    struct timeval tv = {g_conn_timeout, 0};
    ret = select(sockfd + 1, NULL, &wfds, NULL, &tv);
    if (ret <= 0) {
        fprintf(stderr, "network: select returned %d, errno=%d (%s)\n", ret, errno, strerror(errno));
        close(sockfd);
        return -1;
    }
    // 检测连接是否真的成功
    int err = 0;
    socklen_t err_len = sizeof(err);
    getsockopt(sockfd, SOL_SOCKET, SO_ERROR, &err, &err_len);
    if (err != 0) {
        close(sockfd);
        return -1;
    }
CONN_SUCCESS:
    // 设置TCP保活
    kvs_set_tcp_keepalive(sockfd);
    fprintf(stderr, "network: create_persistent_con success fd=%d\n", sockfd);
    return sockfd;
}

// 5. 网络层内部辅助：日志队列操作（入队/出队，带互斥锁，协程安全）
static int sync_queue_push(const char *log, int len) {
    if (log == NULL || len <= 0) return -1;
    pthread_mutex_lock(&g_queue_mtx);
    // 队列满则丢弃（或扩容，根据需求调整）
    int next_tail = (g_queue_tail + 1) % SYNC_QUEUE_MAX;
    if (next_tail == g_queue_head) {
        pthread_mutex_unlock(&g_queue_mtx);
        fprintf(stderr, "network: sync queue full, drop log (len=%d)\n", len);
        return -1;
    }
    // 分配内存并拷贝数据
    g_sync_queue[g_queue_tail].log = (char*)malloc(len);
    memcpy(g_sync_queue[g_queue_tail].log, log, len);
    g_sync_queue[g_queue_tail].len = len;
    g_queue_tail = next_tail;
    pthread_mutex_unlock(&g_queue_mtx);
    return 0;
}
static sync_log_t *sync_queue_pop() {
    pthread_mutex_lock(&g_queue_mtx);
    if (g_queue_head == g_queue_tail) {
        pthread_mutex_unlock(&g_queue_mtx);
        return NULL;
    }
    sync_log_t *log = &g_sync_queue[g_queue_head];
    g_queue_head = (g_queue_head + 1) % SYNC_QUEUE_MAX;
    pthread_mutex_unlock(&g_queue_mtx);
    return log;
}
// 6. 网络层内部辅助：补发缓存队列中的日志（重连成功后调用）
static void sync_queue_replay() {
    if (g_sync_fd < 0) return;
    sync_log_t *log = NULL;
    while ((log = sync_queue_pop()) != NULL) {
        // 非阻塞发送，失败则重新入队并退出
        int ret = send(g_sync_fd, log->log, log->len, MSG_NOSIGNAL);
        if (ret == -1) {
            fprintf(stderr, "network: sync replay send fail, errno=%d (%s)\n", errno, strerror(errno));
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
            sync_queue_push(log->log, log->len);
            free(log->log);
            break;
            } else {
                /* connection likely dead, close and requeue */
                close(g_sync_fd);
                g_sync_fd = -1;
                sync_queue_push(log->log, log->len);
                free(log->log);
                break;
            }
        }
        // 发送成功/其他错误，释放内存
        free(log->log);
        log->log = NULL;
        log->len = 0;
        // 协程yield，避免占用过多CPU
        nty_coroutine_yield(nty_schedule);
    }
}

// 7. 网络层核心协程：主从长连接重连+日志补发（独立协程，与客户端处理并行）
static void ntyco_sync_reconnect(void *arg) {
    (void)arg;
    while (1) {
        // 检测长连接fd是否有效
        if (g_sync_fd < 0) {
            g_sync_fd = create_persistent_con();
            if (g_sync_fd >= 0) {
                printf("network layer: master connect slave success, fd=%d\n", g_sync_fd);
                // 重连成功，补发缓存队列中的日志
                sync_queue_replay();
            } else {
                printf("network layer: master connect slave fail, retry after %ds\n", g_reconn_interval);
                sleep(g_reconn_interval);
            }
        } else {
            // 连接有效，检测fd是否存活（简单方案：依赖TCP保活，或发送空包）
            char test = 0;
            int ret = send(g_sync_fd, &test, 0, 0);
            if (ret == -1) {
                printf("network layer: sync fd invalid, close fd=%d\n", g_sync_fd);
                close(g_sync_fd);
                g_sync_fd = -1;
            }
        }
        // 协程yield，不阻塞调度器
        nty_coroutine_yield(nty_schedule);
    }
}

/************************ 网络层对外接口实现 ************************/
// 1. 主从同步初始化（对外接口，主函数调用）
int ntyco_sync_init(const char *slave_ip,
    uint16_t slave_port,
    int timeout,
    int reconn_interval) {
    if (slave_ip == NULL || strlen(slave_ip) == 0 || slave_port == 0 || timeout <= 0 || reconn_interval <= 0) {
        return -1;
    }
    // 初始化内部配置
    strncpy(g_slave_ip, slave_ip, sizeof(g_slave_ip)-1);
    g_slave_port = slave_port;
    g_conn_timeout = timeout;
    g_reconn_interval = reconn_interval;
    // 初始化缓存队列和互斥锁
    memset(g_sync_queue, 0, sizeof(g_sync_queue));
    pthread_mutex_init(&g_queue_mtx, NULL);
    // 初始化长连接fd
    g_sync_fd = -1;
    // printf("network layer: sync init success, slave=%s:%d\n", slave_ip, slave_port);
    return 0;
}

// 2. 数据同步接口（对外核心接口，业务层KV引擎调用）
int ntyco_sync_send(const char *log, int len) {
    // 参数校验
    if (log == NULL || len <= 0) {
        errno = EINVAL;
        return -1;
    }
    // 情况1：长连接有效，非阻塞发送
    if (g_sync_fd >= 0) {
        int ret = send(g_sync_fd, log, len, MSG_NOSIGNAL);
        if (ret == len) {
            // 发送成功
            // printf("发送数据: %s\n", log);
            return 0;
        } else if (ret == -1) {
            fprintf(stderr, "network: send returned -1, errno=%d (%s)\n", errno, strerror(errno));
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                // 发送缓冲区满，加入缓存队列，后续补发
                sync_queue_push(log, len);
                nty_coroutine_yield(nty_schedule);
                return 0;
            } else {
                // 连接失效，关闭fd，加入缓存队列
                printf("network layer: send fail, conn invalid, cache log errno=%d (%s)\n", errno, strerror(errno));
                close(g_sync_fd);
                g_sync_fd = -1;
                sync_queue_push(log, len);
                return 0;
            }
        } else {
            // 部分发送，剩余部分加入缓存
            fprintf(stderr, "network: partial send %d/%d, caching remainder\n", ret, len);
            sync_queue_push(log + ret, len - ret);
            return 0;
        }
    }
    // 情况2：长连接无效，尝试同步建立连接并立即发送（减少主线程异步等待）
    // 如果同步连接失败，再入队等待后台重连补发
    int newfd = create_persistent_con();
    if (newfd >= 0) {
        g_sync_fd = newfd;
        int ret = send(g_sync_fd, log, len, 0);
        if (ret == len) {
            return 0; /* 发送成功 */
        } else if (ret == -1) {
            fprintf(stderr, "network: sync send after connect failed, errno=%d (%s)\n", errno, strerror(errno));
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                sync_queue_push(log, len);
                nty_coroutine_yield(nty_schedule);
                return 0;
            } else {
                close(g_sync_fd);
                g_sync_fd = -1;
                sync_queue_push(log, len);
                return 0;
            }
        } else {
            /* 部分发送，缓存剩余 */
            sync_queue_push(log + ret, len - ret);
            return 0;
        }
    }

    /* 同步连接也失败，打印errno并加入缓存队列由后台重连协程补发 */
    fprintf(stderr, "network: create_persistent_con failed when trying sync send, errno=%d (%s)\n", errno, strerror(errno));
    sync_queue_push(log, len);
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
        ret = recv(fd, buf, 1024, MSG_DONTWAIT); // ① 设为非阻塞recv
        if (ret > 0) {
            // printf("recv: fd = %d, %.*s\n", fd, ret, buf); // 按实际长度打印
            char response[1024] = {0};
            int slength = kvs_handler(buf, ret, response);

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
            // ② 无数据时yield，让出CPU给其他协程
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
        // ② 非阻塞accept，无连接时返回EAGAIN
        int cli_fd = accept(fd, (struct sockaddr*)&remote, &len);
        if (cli_fd < 0) {
            // ③ 无连接时yield，让出CPU给子协程
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                nty_coroutine_yield(nty_schedule);
                continue;
            }
            perror("accept fail");
            continue;
        }

        // ④ 客户端fd也设为非阻塞
        int flags = fcntl(cli_fd, F_GETFL, 0);
        fcntl(cli_fd, F_SETFL, flags | O_NONBLOCK);

        // 创建子协程
        reader_arg_t *arg_ptr = (reader_arg_t*)malloc(sizeof(reader_arg_t));
        arg_ptr->cli_fd = cli_fd;

        int ret = nty_coroutine_create(nty_schedule, server_reader, arg_ptr);
        if (ret != 0) {
            free(arg_ptr);
            close(cli_fd);
            continue;
        }
    }
}

// 启动协程服务器
int ntyco_start(unsigned short port, msg_handler handler) {
    kvs_handler = handler;

    // 创建调度器
    nty_schedule = nty_schedule_create();
    if (nty_schedule == NULL) {
        printf("创建调度器失败！\n");
        return -1;
    }

    // 创建重连协程（用于主从同步重连和补发）
    int ret = nty_coroutine_create(nty_schedule, ntyco_sync_reconnect, NULL);
    if (ret != 0) {
        printf("创建重连协程失败！\n");
        nty_schedule_destroy(nty_schedule);
        return -1;
    }

    // 创建服务器协程
    ret = nty_coroutine_create(nty_schedule, server, &port);
    if (ret != 0) {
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