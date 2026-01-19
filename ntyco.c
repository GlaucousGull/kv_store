#include "nty_coroutine.h"
#include <arpa/inet.h>
#include <stdlib.h>  // 用于malloc/free
#include <unistd.h>  // 用于close/recv/send
#include <fcntl.h>   // 新增：设置非阻塞需要
#include <errno.h>   // 新增：处理EAGAIN错误

// 全局调度器
static nty_schedule_t *nty_schedule = NULL;

// 定义消息处理器类型
typedef int (*msg_handler)(char *msg, int length, char *response);
static msg_handler kvs_handler;

// 封装客户端fd
typedef struct {
    int cli_fd;  // 客户端fd
} reader_arg_t;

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

    // ① 创建非阻塞监听fd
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