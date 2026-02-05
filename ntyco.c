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
#include "kvs_alloc.h"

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
    char test_buff[] = "RSET shi 22";
    sync_data_to_slaves(test_buff, strlen(test_buff));

    shutdown(fd, SHUT_RD); // 关闭读方向
    return 0;
}

/**
 * @brief 业务层调用：同步数据到所有从机
 * @param data 待同步的指令数据
 * @param len 数据长度
 * @return 发送成功标记
 */
int sync_data_to_slaves(const char *data, int len) {
    if (!data || len <= 0) return -1;

    int fd = g_slave_fd;

    if (fd < 0) {
        printf("无在线从机，跳过同步\n");
        return 0;
    }

    // 网络层执行发送，业务层无感知
    ssize_t ret = send(fd, data, len, 0);
    if (ret <= 0) {
        slave_unregister(fd);
        return -1;
    }
    return 0;
}

/**
 * @brief 同步数据网络协程：仅维护长连接、处理心跳，不执行业务逻辑
 * 只需要保持连接就可以了，如果断开连接那么close(fd)
 */
void slave_network_routine(int fd) {
    char buffer[RECV_BUFFER_SIZE];
    while (1) {
        ssize_t ret = recv(fd, buffer, RECV_BUFFER_SIZE, 0);
        if (ret <= 0) {
            break;
        }
        // 立即yield，让子协程获得执行机会
        nty_coroutine_yield(nty_schedule);
        // 扩展：从机心跳应答处理，纯网络层逻辑
        // printf("从机FD=%d 接收网络报文，长度=%ld\n", fd, ret);
    }
    conn_close(fd);
}

void client_routine(int fd) {
    char buffer[RECV_BUFFER_SIZE];
    char response[RECV_BUFFER_SIZE];
    while (1) {
        ssize_t ret = recv(fd, buffer, RECV_BUFFER_SIZE, 0);
        if (ret < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                nty_coroutine_yield(nty_schedule);
                continue;
            }
            break;
        }
        if (ret == 0) { // 客户端主动关闭连接
            printf("fd=%d: 客户端断开连接\n", fd);
            break;
        }

        // 调用业务处理器解析KV指令
        if (kvs_handler) {
            int resp_len = kvs_handler(buffer, ret, response);
            send(fd, response, resp_len, 0);
        }
    }
    conn_close(fd);
}

/**
 * @brief 客户端/从机读写协程：握手 + 业务分流
 */
void host_server_reader(void *arg) {
    reader_arg_t* arg_ptr = (reader_arg_t*)arg;
    int fd = arg_ptr->cli_fd;
    free(arg);  // 释放入参内存
    printf("开始握手\n");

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
                           sizeof(handshake_hander_t) - recv_len, 0);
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

    // 握手校验
    if (handshake_parse(fd, handshake_buff, recv_len, ctx) != 0) {
        goto exit_err;
    }

    // 核心分流：客户端/从机执行不同逻辑
    if (ctx->type == CONN_TYPE_SLAVE) {
        slave_network_routine(fd);    // 从机：长连接，等待同步
    } else if (ctx->type == CONN_TYPE_CLIENT) {
        client_routine(fd);   // 客户端：处理业务指令
    }

    return;

exit_err:
    conn_close(fd);
}

// 主机服务器主协程：监听端口+处理连接时间
void host_server(void* arg) {
    unsigned short port = *(unsigned short*)arg;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if(fd < 0) {
        printf("socket fail");
        return;
    }

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in local, remote;
    local.sin_family = AF_INET;
    local.sin_port = htons(port);
    local.sin_addr.s_addr = INADDR_ANY;
    bind(fd, (struct sockaddr*)&local, sizeof(struct sockaddr_in));

    listen(fd, 20);
    printf("监听端口连接\n");

    // 监听连接事件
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

        // printf("连接建立%d\n", cli_fd);
        // 连接建立后初始状态设置
        g_conn_pool[cli_fd].fd = cli_fd;
        g_conn_pool[cli_fd].type = CONN_TYPE_UNKNOWN;
        g_conn_pool[cli_fd].state = CONN_STATE_INIT;
        g_conn_pool[cli_fd].handshaking_deadline = time(NULL) + HANDSHAKE_TIMEOUT_SEC;    // 设置超时时间

        // 客户端fd也设为非阻塞
        int flags = fcntl(cli_fd, F_GETFL, 0);
        fcntl(cli_fd, F_SETFL, flags | O_NONBLOCK);
        
        // 创建子协程
        reader_arg_t *arg_ptr = (reader_arg_t*)malloc(sizeof(reader_arg_t));
        arg_ptr->cli_fd = cli_fd;
        
        printf("创建子协程\n");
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

// 全局主机fd标记
int g_host_fd;

// 主机ip
char host_ip[] = "192.168.232.140";
// 主机端口
unsigned short host_port = 2000;

int slave_connect_to_host(void) {
    // 创建TCP套接字
    int host_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (host_fd < 0) {
        perror("socket create failed");
        return -1;
    }

    // 端口复用设置
    int opt = 1;
    if (setsockopt(host_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        perror("setsockopt SO_REUSEADDR failed");
        close(host_fd);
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
    // 连接建立，发起握手请求
    handshake_hander_t headPack;
    headPack.magic     = htons(KVS_HANDSHAKE_MAGIC); 
    headPack.conn_type = htons(CONN_TYPE_SLAVE);
    headPack.version   = htons(0);
    headPack.reserved  = htons(0);
    send(host_fd, (char*)&headPack, sizeof(headPack), 0);

    printf("连接主机\n");

    // 这里是从机，接下里只需要收数据，关闭fd的写方向
    shutdown(host_fd, SHUT_WR);
    return host_fd;
}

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

            if(fd != g_host_fd) {
                ret = send(fd, response, slength, MSG_DONTWAIT);
                // if (ret > 0) {
                //     printf("send: fd = %d, %s\n", fd, response);
                // }
                if (ret == -1) {
                    close(fd);
                    break;
                }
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

// 从机服务器主协程
void slave_server(void* arg) {
    // 与主机连接连接
    g_host_fd = slave_connect_to_host();
    if(g_host_fd < 0) {
        printf("slave_connect_to_host fail\n");
        return;
    }
    // 创建协程处理主机的数据同步
    reader_arg_t *arg_ptr = (reader_arg_t*)malloc(sizeof(reader_arg_t));
    arg_ptr->cli_fd = g_host_fd;

    int ret = nty_coroutine_create(nty_schedule, slave_server_reader, arg_ptr);
    if (ret != 0) {
        free(arg_ptr);
        close(g_host_fd);
        return;
    }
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
    
    for(int i = 0; i < MAX_CONNECTIONS; i++) {
        if(g_conn_pool[i].fd != -1) {
            close(g_conn_pool[i].fd);
        }
    }
    free(g_conn_pool);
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
}void ntyco_sync_send(char *msg, int len) {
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
