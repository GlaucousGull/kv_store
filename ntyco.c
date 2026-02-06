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
#include <string.h>
#include <time.h>
#define ENABLE_MEMPOOL 0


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

// 全局调度器
static nty_schedule_t *nty_schedule = NULL;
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

// 从机服务端 IP + 端口，根据你的实际环境修改
#define SLAVE_SERVER_IP    "192.168.232.137"
#define SLAVE_SERVER_PORT  2000
// 连接超时/重试适配协作式协程
#define SYNC_SEND_TIMEOUT  3
#define SYNC_TIMEOUT_SEC   5
/**
 * @brief 业务层调用：同步数据到所有从机（短连接版本）
 * @param data 待同步的指令数据
 * @param len 数据长度
 * @return 0成功，-1失败
 */
int sync_data_to_slaves(const char *data, int len) {
    // 入参合法性校验（保留原有逻辑）
    if (!data || len <= 0) {
        return -1;
    }

    // 1. 创建TCP套接字
    int sock_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (sock_fd < 0) {
        perror("sync socket create failed");
        return -1;
    }

    // 2. 设置为非阻塞模式，适配协程调度
    int flags = fcntl(sock_fd, F_GETFL, 0);
    if (fcntl(sock_fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        perror("sync socket set nonblock failed");
        close(sock_fd);
        return -1;
    }

    // 3. 配置从机地址结构
    struct sockaddr_in slave_addr;
    memset(&slave_addr, 0, sizeof(slave_addr));
    slave_addr.sin_family = AF_INET;
    slave_addr.sin_port = htons(SLAVE_SERVER_PORT);
    if (inet_pton(AF_INET, SLAVE_SERVER_IP, &slave_addr.sin_addr) <= 0) {
        perror("slave ip convert failed");
        close(sock_fd);
        return -1;
    }

    // 4. 非阻塞connect发起连接
    int ret = connect(sock_fd, (struct sockaddr *)&slave_addr, sizeof(slave_addr));
    // 连接正在处理中（非阻塞模式标准行为），协程让出CPU等待
    if (ret < 0 && errno == EINPROGRESS) {
        nty_coroutine_yield(nty_schedule);
    } else if (ret < 0) {
        // 连接直接失败
        perror("sync connect to slave failed");
        close(sock_fd);
        return -1;
    }

    // printf("同步数据给从机 %s:%d, data = %.*s\n", 
        //    SLAVE_SERVER_IP, SLAVE_SERVER_PORT, len, data);

    // 5. 非阻塞发送数据，处理半包/缓冲区满场景
    size_t sent_len = 0;
    while (sent_len < (size_t)len) {
        ssize_t send_ret = send(sock_fd, 
                                data + sent_len, 
                                len - sent_len, 
                                MSG_DONTWAIT);
        if (send_ret > 0) {
            // 成功发送部分数据，累计长度
            sent_len += send_ret;
            continue;
        }
        // 发送缓冲区满，让出协程，后续重试
        if (send_ret < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            // printf("fd=%d: 发送缓冲区满，协程让出重试\n", sock_fd);
            nty_coroutine_yield(nty_schedule);
            continue;
        }
        // 发送异常，退出并关闭连接
        perror("sync data send failed");
        close(sock_fd);
        return -1;
    }

    // 6. 数据发送完成，短连接核心：立即关闭连接
    // printf("fd=%d: 数据同步完成，关闭短连接\n", sock_fd);
    close(sock_fd);

    // 保留原有返回值规则：全部发送成功返回0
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
            printf("recv: fd=%d, 长度=%zd, 数据=%.*s\n", fd, ret, (int)ret, buffer);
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
    conn_close(fd);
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
        if (ret != 0) {
            printf("子协程创建失败\n");
            free(arg_ptr);
            conn_close(cli_fd);
            continue;
        }
        // 创建子协程后，立即yield，让子协程获得执行机会
        nty_coroutine_yield(nty_schedule);
    }
}

// 启动协程主机服务器
int host_ntyco_start(unsigned short port, msg_handler handler) {
    kvs_handler = handler;
    slave_manager_init();
    conn_pool_init();
    // 创建调度器
    nty_schedule = nty_schedule_create();
    if (nty_schedule == NULL) {
        printf("创建调度器失败！\n");
        return -1;
    }

    // 创建服务器协程
    int ret = nty_coroutine_create(nty_schedule, host_server, &port);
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

// ================= 从机模块 =================

#if 0
// 全局主机fd标记
int g_host_fd;
#endif

// 主机ip
char host_ip[] = "192.168.232.140";
// 主机端口
unsigned short host_port = 2000;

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

// 协程函数：处理客户端读写
void slave_server_reader(void *arg) {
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

// 从机服务器主协程
void slave_server(void* arg) {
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

        int ret = nty_coroutine_create(nty_schedule, slave_server_reader, arg_ptr);
        if (ret != 0) {
            free(arg_ptr);
            close(cli_fd);
            continue;
        }
    }
}

// 启动协程从机服务器
int slave_ntyco_start(unsigned short port, msg_handler handler) {
    kvs_handler = handler;
    // 创建调度器
    nty_schedule = nty_schedule_create();
    if (nty_schedule == NULL) {
        printf("创建调度器失败！\n");
        return -1;
    }

    // 创建服务器协程
    int ret = nty_coroutine_create(nty_schedule, slave_server, &port);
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
    slave_manager_init();
    // 创建调度器
    nty_schedule = nty_schedule_create();
    if (nty_schedule == NULL) {
        printf("创建调度器失败！\n");
        return -1;
    }

    // 创建服务器协程
    int ret = nty_coroutine_create(nty_schedule, server, &port);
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
