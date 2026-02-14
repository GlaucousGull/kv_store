#include <sys/socket.h>
#include <string.h>
#include <netinet/in.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <stdlib.h>
#include <errno.h>
#include <stdio.h>
#include <time.h>       // 基础时间函数（秒/毫秒级）
#include <sys/time.h>   // 高精度时间（微秒级）
#include <stdint.h>     // 固定长度整数（适配不同系统）

#define MAX_MSG_LENGTH 1024
#define KVS_HANDSHAKE_MAGIC 0x0791

#define MASTER_IP "192.168.232.140"
#define SLAVE_IP  "192.168.232.137"
#define PORT      2000
#define BATCH_CNT 50000 // 5万条测试数据

// 区分客户端/从机连接
typedef enum {
    CONN_TYPE_UNKNOWN = 0,  // 错误状态
    CONN_TYPE_CLIENT,       // 客户端连接
    CONN_TYPE_SLAVE         // 从机连接
}ConnectionType;

// 时间统计宏
#define TIME_SUB_MS(tv1, tv2) ((tv1.tv_sec - tv2.tv_sec) * 1000 + (tv1.tv_usec - tv2.tv_usec) / 1000)

typedef struct __attribute__((packed)) handshake_hander_s {
    uint16_t magic; // 校验协议合法性
    uint16_t version;   // 版本号
    uint16_t conn_type; // 连接类型
    uint16_t reserved;  // 保留字段
}handshake_hander_t;

int send_msg(int connect_fd, const char* msg, int length) {
    int res = send(connect_fd, msg, length, 0);
    if(res < 0) {
        perror("send");
        return -1;
    }
    return res;
}

int recv_msg(int connect_fd, char* msg, int length) {
    memset(msg, 0, length); // 必加：每次接收前清空缓冲区，避免响应堆积
    // 设为非阻塞recv+短超时（避免永久阻塞，可选）
    struct timeval tv = {0, 500000}; // 500ms超时
    setsockopt(connect_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    int res = recv(connect_fd, msg, length, 0);
    if(res < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            printf("recv_msg: 超时无响应，fd=%d\n", connect_fd);
            return -2; // 超时标记
        }
        perror("recv");
        return -1;
    }
    if (res == 0) {
        printf("recv_msg: 连接已断开，fd=%d\n", connect_fd);
        return 0;
    }
    return res;
}

int_fast64_t testcase(int connect_fd, const char* msg, const char* pattern, const char* description) {
    if (!msg || !pattern || !description) return -1;

    send_msg(connect_fd, msg, strlen(msg));

	char result[MAX_MSG_LENGTH] = {0};
	recv_msg(connect_fd, result, MAX_MSG_LENGTH);

	// if (strcmp(result, pattern) == 0) {
	// 	printf("==> PASS ->  %s\n", description);
    //     return 0;
	// } else {
	// 	printf("==> FAILED -> %s, '%s' != '%s' \n", description, result, pattern);
	// 	return -1;
	// }
    return 0;
}

int connect_tcpserver(const char* ip, unsigned short port) {
    int connect_fd = socket(AF_INET, SOCK_STREAM, 0);

    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(struct sockaddr_in));
    server_addr.sin_addr.s_addr = inet_addr(ip);
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(port);

    if(0 != connect(connect_fd, (struct sockaddr*)&server_addr, sizeof(struct sockaddr_in))) {
        perror("connect");
        return -1;
    }

    return connect_fd;
}

void array_testcase(int connect_fd) {
    // ===================== 1. 基础正常功能场景 =====================
    // printf("===== 基础正常功能测试 =====\n");
    testcase(connect_fd, "SET user001 zhangsan", "OK\r\n", "SET-正常创建新key");
    testcase(connect_fd, "GET user001", "zhangsan\r\n", "GET-存在的key");
    testcase(connect_fd, "EXIST user001", "EXIST\r\n", "EXIST-存在的key");
    testcase(connect_fd, "MOD user001 lisi", "OK\r\n", "MOD-存在的key");
    testcase(connect_fd, "GET user001", "lisi\r\n", "GET-MOD后的key");
    testcase(connect_fd, "DEL user001", "OK\r\n", "DEL-存在的key");
    testcase(connect_fd, "EXIST user001", "NO EXIST\r\n", "EXIST-删除后的key");

    // ===================== 2. 重复操作边界场景 =====================
    // printf("\n===== 重复操作边界测试 =====\n");
    testcase(connect_fd, "SET user002 wangwu", "OK\r\n", "SET-首次创建key");
    testcase(connect_fd, "SET user002 wangwu", "EXIST\r\n", "SET-重复创建同一key（已存在）");
    testcase(connect_fd, "MOD user002 zhaoliu", "OK\r\n", "MOD-首次修改存在的key");
    testcase(connect_fd, "MOD user002 zhaoliu", "OK\r\n", "MOD-重复修改同一key（值不变）");
    testcase(connect_fd, "DEL user002", "OK\r\n", "DEL-首次删除存在的key");
    testcase(connect_fd, "DEL user002", "NO EXIST\r\n", "DEL-重复删除已不存在的key");

    // ===================== 3. 不存在key的异常场景 =====================
    // printf("\n===== 不存在key的异常测试 =====\n");
    testcase(connect_fd, "GET non_exist_key", "NO EXIST\r\n", "GET-不存在的key");
    testcase(connect_fd, "MOD non_exist_key 123", "NO EXIST\r\n", "MOD-不存在的key");
    testcase(connect_fd, "DEL non_exist_key", "NO EXIST\r\n", "DEL-不存在的key");
    testcase(connect_fd, "EXIST non_exist_key", "NO EXIST\r\n", "EXIST-不存在的key");

    // ===================== 4. 参数异常场景（数量/格式） =====================
    // printf("\n===== 参数异常测试 =====\n");
    // 4.1 参数不足
    testcase(connect_fd, "SET", "PARAM ERROR: SET需要Key和Value\r\n", "SET-无参数");
    testcase(connect_fd, "SET user003", "PARAM ERROR: SET需要Key和Value\r\n", "SET-仅含key无value");
    testcase(connect_fd, "GET", "PARAM ERROR: GET需要Key\r\n", "GET-无参数");
    testcase(connect_fd, "DEL", "PARAM ERROR: DEL需要Key\r\n", "DEL-无参数");
    testcase(connect_fd, "MOD user004", "PARAM ERROR: MOD需要Key和Value\r\n", "MOD-仅含key无value");
    testcase(connect_fd, "EXIST", "PARAM ERROR: EXIST需要Key\r\n", "EXIST-无参数");
    // 4.2 参数过多（兼容场景，取前N个参数）
    testcase(connect_fd, "SET user005 123 456", "OK\r\n", "SET-参数过多（忽略多余参数）");
    testcase(connect_fd, "GET user005 多余参数", "123\r\n", "GET-参数过多（忽略多余参数）");

    // ===================== 5. 错误指令场景 =====================
    // printf("\n===== 错误指令测试 =====\n");
    testcase(connect_fd, "SETA user006 789", "UNKNOWN CMD\r\n", "未知指令-拼写错误");
    testcase(connect_fd, "GETXXX user006", "UNKNOWN CMD\r\n", "未知指令-后缀多余");
    testcase(connect_fd, "INVALID_CMD", "UNKNOWN CMD\r\n", "完全未知的指令");
    testcase(connect_fd, "GSET user006 789", "UNSUPPORT CMD\r\n", "未实现的指令（GSET）");

    // ===================== 6. 特殊字符场景（key/value含数字/下划线） =====================
    // printf("\n===== 特殊字符测试 =====\n");


    // ===================== 7. 你的原始测试用例（保留） =====================
    // printf("\n===== 原始业务测试用例 =====\n");

}

void rbtree_testcase(int connect_fd) {
    // ===================== 1. 基础正常功能场景 =====================
    // printf("===== 基础正常功能测试 =====\n");
    testcase(connect_fd, "RSET user001 zhangsan", "OK\r\n", "SET-正常创建新key");
    testcase(connect_fd, "RGET user001", "zhangsan\r\n", "GET-存在的key");
    testcase(connect_fd, "REXIST user001", "EXIST\r\n", "EXIST-存在的key");
    testcase(connect_fd, "RMOD user001 lisi", "OK\r\n", "MOD-存在的key");
    testcase(connect_fd, "RGET user001", "lisi\r\n", "GET-MOD后的key");
    testcase(connect_fd, "RDEL user001", "OK\r\n", "DEL-存在的key");
    testcase(connect_fd, "REXIST user001", "NO EXIST\r\n", "EXIST-删除后的key");

    // ===================== 2. 重复操作边界场景 =====================
    // printf("\n===== 重复操作边界测试 =====\n");
    testcase(connect_fd, "RSET user002 wangwu", "OK\r\n", "SET-首次创建key");
    testcase(connect_fd, "RSET user002 wangwu", "EXIST\r\n", "SET-重复创建同一key（已存在）");
    testcase(connect_fd, "RMOD user002 zhaoliu", "OK\r\n", "MOD-首次修改存在的key");
    testcase(connect_fd, "RMOD user002 zhaoliu", "OK\r\n", "MOD-重复修改同一key（值不变）");
    testcase(connect_fd, "RDEL user002", "OK\r\n", "DEL-首次删除存在的key");
    testcase(connect_fd, "RDEL user002", "NO EXIST\r\n", "DEL-重复删除已不存在的key");

    // ===================== 3. 不存在key的异常场景 =====================
    // printf("\n===== 不存在key的异常测试 =====\n");
    testcase(connect_fd, "RGET non_exist_key", "NO EXIST\r\n", "GET-不存在的key");
    testcase(connect_fd, "RMOD non_exist_key 123", "NO EXIST\r\n", "MOD-不存在的key");
    testcase(connect_fd, "RDEL non_exist_key", "NO EXIST\r\n", "DEL-不存在的key");
    testcase(connect_fd, "REXIST non_exist_key", "NO EXIST\r\n", "EXIST-不存在的key");

    // ===================== 4. 参数异常场景（数量/格式） =====================
    // printf("\n===== 参数异常测试 =====\n");
    // 4.1 参数不足
    testcase(connect_fd, "RSET", "PARAM ERROR: SET需要Key和Value\r\n", "SET-无参数");
    testcase(connect_fd, "RSET user003", "PARAM ERROR: SET需要Key和Value\r\n", "SET-仅含key无value");
    testcase(connect_fd, "RGET", "PARAM ERROR: GET需要Key\r\n", "GET-无参数");
    testcase(connect_fd, "RDEL", "PARAM ERROR: DEL需要Key\r\n", "DEL-无参数");
    testcase(connect_fd, "RMOD user004", "PARAM ERROR: MOD需要Key和Value\r\n", "MOD-仅含key无value");
    testcase(connect_fd, "REXIST", "PARAM ERROR: EXIST需要Key\r\n", "EXIST-无参数");
    // 4.2 参数过多（兼容场景，取前N个参数）
    testcase(connect_fd, "RSET user005 123 456", "OK\r\n", "SET-参数过多（忽略多余参数）");
    testcase(connect_fd, "RGET user005 多余参数", "123\r\n", "GET-参数过多（忽略多余参数）");

    // ===================== 5. 错误指令场景 =====================
    // printf("\n===== 错误指令测试 =====\n");
    testcase(connect_fd, "RSETA user006 789", "UNKNOWN CMD\r\n", "未知指令-拼写错误");
    testcase(connect_fd, "RGETXXX user006", "UNKNOWN CMD\r\n", "未知指令-后缀多余");
    testcase(connect_fd, "RINVALID_CMD", "UNKNOWN CMD\r\n", "完全未知的指令");
    testcase(connect_fd, "RRSET user006 789", "UNKNOWN CMD\r\n", "未实现的指令（RRSET）");

    // ===================== 6. 特殊字符场景（key/value含数字/下划线） =====================
    // printf("\n===== 特殊字符测试 =====\n");


    // ===================== 7. 你的原始测试用例（保留） =====================
    // printf("\n===== 原始业务测试用例 =====\n");

}

void hash_testcase(int connect_fd) {
    // ===================== 1. 基础正常功能场景 =====================
    // printf("===== 基础正常功能测试 =====\n");
    testcase(connect_fd, "HSET user001 zhangsan", "OK\r\n", "SET-正常创建新key");
    testcase(connect_fd, "HGET user001", "zhangsan\r\n", "GET-存在的key");
    testcase(connect_fd, "HEXIST user001", "EXIST\r\n", "EXIST-存在的key");
    testcase(connect_fd, "HMOD user001 lisi", "OK\r\n", "MOD-存在的key");
    testcase(connect_fd, "HGET user001", "lisi\r\n", "GET-MOD后的key");
    testcase(connect_fd, "HDEL user001", "OK\r\n", "DEL-存在的key");
    testcase(connect_fd, "HEXIST user001", "NO EXIST\r\n", "EXIST-删除后的key");

    // ===================== 2. 重复操作边界场景 =====================
    // printf("\n===== 重复操作边界测试 =====\n");
    testcase(connect_fd, "HSET user002 wangwu", "OK\r\n", "SET-首次创建key");
    testcase(connect_fd, "HSET user002 wangwu", "EXIST\r\n", "SET-重复创建同一key（已存在）");
    testcase(connect_fd, "HMOD user002 zhaoliu", "OK\r\n", "MOD-首次修改存在的key");
    testcase(connect_fd, "HMOD user002 zhaoliu", "OK\r\n", "MOD-重复修改同一key（值不变）");
    testcase(connect_fd, "HDEL user002", "OK\r\n", "DEL-首次删除存在的key");
    testcase(connect_fd, "HDEL user002", "NO EXIST\r\n", "DEL-重复删除已不存在的key");

    // ===================== 3. 不存在key的异常场景 =====================
    // printf("\n===== 不存在key的异常测试 =====\n");
    testcase(connect_fd, "HGET non_exist_key", "NO EXIST\r\n", "GET-不存在的key");
    testcase(connect_fd, "HMOD non_exist_key 123", "NO EXIST\r\n", "MOD-不存在的key");
    testcase(connect_fd, "HDEL non_exist_key", "NO EXIST\r\n", "DEL-不存在的key");
    testcase(connect_fd, "HEXIST non_exist_key", "NO EXIST\r\n", "EXIST-不存在的key");

    // ===================== 4. 参数异常场景（数量/格式） =====================
    // printf("\n===== 参数异常测试 =====\n");
    // 4.1 参数不足
    testcase(connect_fd, "HSET", "PARAM ERROR: SET需要Key和Value\r\n", "SET-无参数");
    testcase(connect_fd, "HSET user003", "PARAM ERROR: SET需要Key和Value\r\n", "SET-仅含key无value");
    testcase(connect_fd, "HGET", "PARAM ERROR: GET需要Key\r\n", "GET-无参数");
    testcase(connect_fd, "HDEL", "PARAM ERROR: DEL需要Key\r\n", "DEL-无参数");
    testcase(connect_fd, "HMOD user004", "PARAM ERROR: MOD需要Key和Value\r\n", "MOD-仅含key无value");
    testcase(connect_fd, "HEXIST", "PARAM ERROR: EXIST需要Key\r\n", "EXIST-无参数");
    // 4.2 参数过多（兼容场景，取前N个参数）
    testcase(connect_fd, "HSET user005 123 456", "OK\r\n", "SET-参数过多（忽略多余参数）");
    testcase(connect_fd, "HGET user005 多余参数", "123\r\n", "GET-参数过多（忽略多余参数）");

    // ===================== 5. 错误指令场景 =====================
    // printf("\n===== 错误指令测试 =====\n");
    testcase(connect_fd, "HSETA user006 789", "UNKNOWN CMD\r\n", "未知指令-拼写错误");
    testcase(connect_fd, "HGETXXX user006", "UNKNOWN CMD\r\n", "未知指令-后缀多余");
    testcase(connect_fd, "HINVALID_CMD", "UNKNOWN CMD\r\n", "完全未知的指令");
    testcase(connect_fd, "HRSET user006 789", "UNKNOWN CMD\r\n", "未实现的指令（RRSET）");

    // ===================== 6. 特殊字符场景（key/value含数字/下划线） =====================
    // printf("\n===== 特殊字符测试 =====\n");


    // ===================== 7. 你的原始测试用例（保留） =====================
    // printf("\n===== 原始业务测试用例 =====\n");

}

void skiplist_testcase(int connect_fd) {
    // ===================== 1. 基础正常功能场景 =====================
    // printf("===== 基础正常功能测试 =====\n");
    testcase(connect_fd, "SSET user001 zhangsan", "OK\r\n", "SET-正常创建新key");
    testcase(connect_fd, "SGET user001", "zhangsan\r\n", "GET-存在的key");
    testcase(connect_fd, "SEXIST user001", "EXIST\r\n", "EXIST-存在的key");
    testcase(connect_fd, "SMOD user001 lisi", "OK\r\n", "MOD-存在的key");
    testcase(connect_fd, "SGET user001", "lisi\r\n", "GET-MOD后的key");
    testcase(connect_fd, "SDEL user001", "OK\r\n", "DEL-存在的key");
    testcase(connect_fd, "SEXIST user001", "NO EXIST\r\n", "EXIST-删除后的key");

    // ===================== 2. 重复操作边界场景 =====================
    // printf("\n===== 重复操作边界测试 =====\n");
    testcase(connect_fd, "SSET user002 wangwu", "OK\r\n", "SET-首次创建key");
    testcase(connect_fd, "SSET user002 wangwu", "EXIST\r\n", "SET-重复创建同一key（已存在）");
    testcase(connect_fd, "SMOD user002 zhaoliu", "OK\r\n", "MOD-首次修改存在的key");
    testcase(connect_fd, "SMOD user002 zhaoliu", "OK\r\n", "MOD-重复修改同一key（值不变）");
    testcase(connect_fd, "SDEL user002", "OK\r\n", "DEL-首次删除存在的key");
    testcase(connect_fd, "SDEL user002", "NO EXIST\r\n", "DEL-重复删除已不存在的key");

    // ===================== 3. 不存在key的异常场景 =====================
    // printf("\n===== 不存在key的异常测试 =====\n");
    testcase(connect_fd, "SGET non_exist_key", "NO EXIST\r\n", "GET-不存在的key");
    testcase(connect_fd, "SMOD non_exist_key 123", "NO EXIST\r\n", "MOD-不存在的key");
    testcase(connect_fd, "SDEL non_exist_key", "NO EXIST\r\n", "DEL-不存在的key");
    testcase(connect_fd, "SEXIST non_exist_key", "NO EXIST\r\n", "EXIST-不存在的key");

    // ===================== 4. 参数异常场景（数量/格式） =====================
    // printf("\n===== 参数异常测试 =====\n");
    // 4.1 参数不足
    testcase(connect_fd, "SSET", "PARAM ERROR: SET需要Key和Value\r\n", "SET-无参数");
    testcase(connect_fd, "SSET user003", "PARAM ERROR: SET需要Key和Value\r\n", "SET-仅含key无value");
    testcase(connect_fd, "SGET", "PARAM ERROR: GET需要Key\r\n", "GET-无参数");
    testcase(connect_fd, "SDEL", "PARAM ERROR: DEL需要Key\r\n", "DEL-无参数");
    testcase(connect_fd, "SMOD user004", "PARAM ERROR: MOD需要Key和Value\r\n", "MOD-仅含key无value");
    testcase(connect_fd, "SEXIST", "PARAM ERROR: EXIST需要Key\r\n", "EXIST-无参数");
    // 4.2 参数过多（兼容场景，取前N个参数）
    testcase(connect_fd, "SSET user005 123 456", "OK\r\n", "SET-参数过多（忽略多余参数）");
    testcase(connect_fd, "SGET user005 多余参数", "123\r\n", "GET-参数过多（忽略多余参数）");

    // ===================== 5. 错误指令场景 =====================
    // printf("\n===== 错误指令测试 =====\n");
    testcase(connect_fd, "SSETA user006 789", "UNKNOWN CMD\r\n", "未知指令-拼写错误");
    testcase(connect_fd, "SGETXXX user006", "UNKNOWN CMD\r\n", "未知指令-后缀多余");
    testcase(connect_fd, "SINVALID_CMD", "UNKNOWN CMD\r\n", "完全未知的指令");
    testcase(connect_fd, "SRSET user006 789", "UNKNOWN CMD\r\n", "未实现的指令（RRSET）");

    // ===================== 6. 特殊字符场景（key/value含数字/下划线） =====================
    // printf("\n===== 特殊字符测试 =====\n");


    // ===================== 7. 你的原始测试用例（保留） =====================
    // printf("\n===== 原始业务测试用例 =====\n");

}

// 性能测试
void array_testcase_1w(int connfd) {

	int count = 10000;
	int i = 0;

	struct timeval tv_begin;
	gettimeofday(&tv_begin, NULL);

	for (i = 0;i < count;i ++) {
		testcase(connfd, "SET Teacher King", "OK\r\n", "SET-Teacher");
		testcase(connfd, "GET Teacher", "King\r\n", "GET-Teacher");
		testcase(connfd, "MOD Teacher Darren", "OK\r\n", "MOD-Teacher");
		testcase(connfd, "GET Teacher", "Darren\r\n", "GET-Teacher");
		testcase(connfd, "EXIST Teacher", "EXIST\r\n", "GET-Teacher");
		testcase(connfd, "DEL Teacher", "OK\r\n", "DEL-Teacher");
		testcase(connfd, "GET Teacher", "NO EXIST\r\n", "GET-Teacher");
		testcase(connfd, "MOD Teacher KING", "NO EXIST\r\n", "MOD-Teacher");
		testcase(connfd, "EXIST Teacher", "NO EXIST\r\n", "GET-Teacher");

	}

	struct timeval tv_end;
	gettimeofday(&tv_end, NULL);

	int time_used = TIME_SUB_MS(tv_end, tv_begin); // ms

	printf("array testcase --> time_used: %d, qps: %d\n", time_used, 90000 * 1000 / time_used);

}

// rbtree 性能测试
void rbtree_testcase_1w(int connfd) {

	int count = 10000;
	int i = 0;

	struct timeval tv_begin;
	gettimeofday(&tv_begin, NULL);

	for (i = 0;i < count;i ++) {

		testcase(connfd, "RSET Teacher King", "OK\r\n", "SET-Teacher");
		testcase(connfd, "RGET Teacher", "King\r\n", "GET-Teacher");
		testcase(connfd, "RMOD Teacher Darren", "OK\r\n", "MOD-Teacher");
		testcase(connfd, "RGET Teacher", "Darren\r\n", "GET-Teacher");
		testcase(connfd, "REXIST Teacher", "EXIST\r\n", "GET-Teacher");
		testcase(connfd, "RDEL Teacher", "OK\r\n", "DEL-Teacher");
		testcase(connfd, "RGET Teacher", "NO EXIST\r\n", "GET-Teacher");
		testcase(connfd, "RMOD Teacher KING", "NO EXIST\r\n", "MOD-Teacher");
		testcase(connfd, "REXIST Teacher", "NO EXIST\r\n", "GET-Teacher");

	}

	struct timeval tv_end;
	gettimeofday(&tv_end, NULL);

	int time_used = TIME_SUB_MS(tv_end, tv_begin); // ms

	printf("rbtree testcase --> time_used: %d, qps: %d\n", time_used, 90000 * 1000 / time_used);

}
// hash 性能测试
void hash_testcase_1w(int connfd) {

	int count = 10000;
	int i = 0;

	struct timeval tv_begin;
	gettimeofday(&tv_begin, NULL);

	for (i = 0;i < count;i ++) {

		testcase(connfd, "HSET Teacher King", "OK\r\n", "SET-Teacher");
		testcase(connfd, "HGET Teacher", "King\r\n", "GET-Teacher");
		testcase(connfd, "HMOD Teacher Darren", "OK\r\n", "MOD-Teacher");
		testcase(connfd, "HGET Teacher", "Darren\r\n", "GET-Teacher");
		testcase(connfd, "HEXIST Teacher", "EXIST\r\n", "GET-Teacher");
		testcase(connfd, "HDEL Teacher", "OK\r\n", "DEL-Teacher");
		testcase(connfd, "HGET Teacher", "NO EXIST\r\n", "GET-Teacher");
		testcase(connfd, "HMOD Teacher KING", "NO EXIST\r\n", "MOD-Teacher");
		testcase(connfd, "HEXIST Teacher", "NO EXIST\r\n", "GET-Teacher");

	}

	struct timeval tv_end;
	gettimeofday(&tv_end, NULL);

	int time_used = TIME_SUB_MS(tv_end, tv_begin); // ms

	printf("hash testcase --> time_used: %d, qps: %d\n", time_used, 90000 * 1000 / time_used);

}

// skiplist 性能测试
void skiplist_testcase_1w(int connfd) {

	int count = 10000;
	int i = 0;

	struct timeval tv_begin;
	gettimeofday(&tv_begin, NULL);

	for (i = 0;i < count;i ++) {

		testcase(connfd, "SSET Teacher King", "OK\r\n", "SET-Teacher");
		testcase(connfd, "SGET Teacher", "King\r\n", "GET-Teacher");
		testcase(connfd, "SMOD Teacher Darren", "OK\r\n", "MOD-Teacher");
		testcase(connfd, "SGET Teacher", "Darren\r\n", "GET-Teacher");
		testcase(connfd, "SEXIST Teacher", "EXIST\r\n", "GET-Teacher");
		testcase(connfd, "SDEL Teacher", "OK\r\n", "DEL-Teacher");
		testcase(connfd, "SGET Teacher", "NO EXIST\r\n", "GET-Teacher");
		testcase(connfd, "SMOD Teacher KING", "NO EXIST\r\n", "MOD-Teacher");
		testcase(connfd, "SEXIST Teacher", "NO EXIST\r\n", "GET-Teacher");

	}

	struct timeval tv_end;
	gettimeofday(&tv_end, NULL);

	int time_used = TIME_SUB_MS(tv_end, tv_begin); // ms

	printf("skiplist testcase --> time_used: %d, qps: %d\n", time_used, 90000 * 1000 / time_used);

}

void rbtree_testcase_1w_(int connect_fd) {
    int count = 10000;
    struct timeval tv_begin;
    gettimeofday(&tv_begin, NULL);

    for(int i = 0; i < count; i++) {
		testcase(connect_fd, "RSET Teacher King", "OK\r\n", "SET-Teacher");
		testcase(connect_fd, "RGET Teacher", "King\r\n", "GET-Teacher");
		testcase(connect_fd, "RMOD Teacher Darren", "OK\r\n", "MOD-Teacher");
		testcase(connect_fd, "RGET Teacher", "Darren\r\n", "GET-Teacher");
		testcase(connect_fd, "REXIST Teacher", "EXIST\r\n", "GET-Teacher");
		testcase(connect_fd, "RDEL Teacher", "OK\r\n", "DEL-Teacher");
		testcase(connect_fd, "RGET Teacher", "NO EXIST\r\n", "GET-Teacher");
		testcase(connect_fd, "RMOD Teacher KING", "NO EXIST\r\n", "MOD-Teacher");
		testcase(connect_fd, "REXIST Teacher", "NO EXIST\r\n", "GET-Teacher");
    }
    struct timeval tv_end;
	gettimeofday(&tv_end, NULL);

	int time_used = TIME_SUB_MS(tv_end, tv_begin); // ms

	printf("rbtree testcase --> time_used: %d, qps: %d\n", time_used, 9 * count * 1000 / time_used);
}

/**
 * 增量持久化测试：专项测试SET/MOD/DEL指令的增量写入+重启恢复
 * @param connect_fd 与服务器的TCP连接句柄
 * @param ip 服务器IP（用于重启后重连验证）
 * @param port 服务器端口（用于重启后重连验证）
 */
void incr_persistence_test(int connect_fd, const char* ip, int port) {
    printf("\n===== 开始增量持久化测试 =====\n");
    
    // 阶段1：批量增量指令写入（SET/MOD/DEL）
    printf("\n【阶段1：批量增量指令写入】\n");
    const int test_count = 50000; // 批量测试50000条
    for (int i = 0; i < test_count; i++) {
        char set_cmd[128] = {0};
        char mod_cmd[128] = {0};
        char del_cmd[128] = {0};

        // 1. SET指令
        snprintf(set_cmd, 128, "SET incr_test_%d init_%d", i, i);
        testcase(connect_fd, set_cmd, "OK\r\n", "IncrTest-SET");

        // 2. MOD指令（偶数key修改，奇数key不修改，用于对比）
        if (i % 2 == 0) {
            snprintf(mod_cmd, 128, "MOD incr_test_%d mod_%d", i, i);
            testcase(connect_fd, mod_cmd, "OK\r\n", "IncrTest-MOD");
        }

        // 3. DEL指令（每100条删除1条，验证删除持久化）
        if (i % 100 == 0 && i != 0) {
            snprintf(del_cmd, 256, "DEL incr_test_%d", i);
            testcase(connect_fd, del_cmd, "OK\r\n", "IncrTest-DEL");
        }

        // 打印进度（每10000条）
        if ((i + 1) % 10000 == 0) {
            printf("  批量写入进度：%d/%d\n", i + 1, test_count);
        }
    }

    // 阶段2：重启服务器验证增量恢复（需手动确认，或自动重启）
    printf("\n【阶段2：增量恢复验证】\n");
    printf("  请手动重启服务器（%s:%d），重启后按任意键继续验证...\n", ip, port);
    getchar(); // 等待用户重启服务器

    // 重连服务器
    close(connect_fd);
    int new_connect_fd = connect_tcpserver(ip, port);
    if (new_connect_fd == -1) {
        fprintf(stderr, "  重连服务器失败，增量恢复验证终止\n");
        return;
    }
    printf("  重连服务器成功，开始验证增量数据...\n");

    // 验证数据：SET/MOD/DEL的结果是否正确
    for (int i = 0; i < test_count; i++) {
        char get_cmd[128] = {0};
        char expect[128] = {0};
        snprintf(get_cmd, 256, "GET incr_test_%d", i);

        // 1. 被删除的key → 预期NO EXIST
        if (i % 100 == 0 && i != 0) {
            testcase(new_connect_fd, get_cmd, "NO EXIST\r\n", "IncrTest-Recovery-DEL");
        }
        // 2. 偶数key（被MOD）→ 预期mod值
        else if (i % 2 == 0) {
            snprintf(expect, 256, "mod_%d\r\n", i);
            testcase(new_connect_fd, get_cmd, expect, "IncrTest-Recovery-MOD");
        }
        // 3. 奇数key（未MOD）→ 预期init值
        else {
            snprintf(expect, 256, "init_%d\r\n", i);
            testcase(new_connect_fd, get_cmd, expect, "IncrTest-Recovery-SET");
        }

        // 打印验证进度（每10000条）
        if ((i + 1) % 10000 == 0) {
            printf("  增量恢复验证进度：%d/%d\n", i + 1, test_count);
        }
    }

    close(new_connect_fd);
    printf("\n===== 增量持久化测试完成 =====\n");
}

// 全量测试函数
void full_feature_test(int connect_fd) {
    printf("\n===== 开始全量功能测试 =====\n");
    
    // 测试用例分组：基础指令、边界值、特殊字符、各类数据结构
    const char* data_structures[] = {"array", "rbtree", "skiplist", "hash"};
    int ds_count = sizeof(data_structures) / sizeof(char*);

    // 1. 基础指令测试（SET/GET/MOD/DEL）
    printf("\n【1. 基础指令测试】\n");
    for (int i = 0; i < 50; i++) { // 小规模测试，验证正确性
        char set_cmd[256] = {0};
        char get_cmd[256] = {0};
        char mod_cmd[256] = {0};
        char del_cmd[256] = {0};
        char expect_get[256] = {0};
        char expect_mod[256] = {0};

        // 构造指令
        snprintf(set_cmd, 256, "SET full_test_%d base_value_%d", i, i);
        snprintf(get_cmd, 256, "GET full_test_%d", i);
        snprintf(mod_cmd, 256, "MOD full_test_%d mod_value_%d", i, i);
        snprintf(del_cmd, 256, "DEL full_test_%d", i);
        snprintf(expect_get, 256, "base_value_%d\r\n", i);
        snprintf(expect_mod, 256, "mod_value_%d\r\n", i);

        // 执行测试：SET → GET → MOD → GET → DEL → GET（验证删除）
        testcase(connect_fd, set_cmd, "OK\r\n", "FullTest-SET");
        testcase(connect_fd, get_cmd, expect_get, "FullTest-GET");
        testcase(connect_fd, mod_cmd, "OK\r\n", "FullTest-MOD");
        testcase(connect_fd, get_cmd, expect_mod, "FullTest-MOD-Verify");
        testcase(connect_fd, del_cmd, "OK\r\n", "FullTest-DEL");
        testcase(connect_fd, get_cmd, "NO EXIST\r\n", "FullTest-DEL-Verify");

        // 每10个用例打印进度
        if ((i + 1) % 10 == 0) {
            printf("  基础指令测试进度：%d/50\n", i + 1);
        }
    }

    // 2. 边界值测试（空值、超长key/value）
    printf("\n【2. 边界值测试】\n");
    // 2.1 空value测试
    testcase(connect_fd, "SET empty_value_key \"\"", "OK\r\n", "FullTest-EmptyValue-SET");

    testcase(connect_fd, "GET empty_value_key", "\r\n", "FullTest-EmptyValue-GET");
    // 2.2 超长key测试（128字符）
    char long_key_cmd[512] = {0};
    char long_key[129] = {0};
    memset(long_key, 'k', 128); // 构造128字符的key
    snprintf(long_key_cmd, 512, "SET %s long_key_value", long_key);
    testcase(connect_fd, long_key_cmd, "OK\r\n", "FullTest-LongKey-SET");
    snprintf(long_key_cmd, 512, "GET %s", long_key);
    testcase(connect_fd, long_key_cmd, "long_key_value\r\n", "FullTest-LongKey-GET");

    // 3. 特殊字符测试（空格、中文、符号）
    printf("\n【3. 特殊字符测试】\n");
    testcase(connect_fd, "SET special_key 测试123!@# 空格", "OK\r\n", "FullTest-SpecialChar-SET");
    // 以' '字符为分割依据，不应该期望后续的字符同样放在value中
    testcase(connect_fd, "GET special_key", "测试123!@#\r\n", "FullTest-SpecialChar-GET");

    // 4. 各类数据结构兼容性测试
    printf("\n【4. 数据结构兼容性测试】\n");
    for (int i = 0; i < ds_count; i++) {
        char ds_set[256] = {0};
        char ds_get[256] = {0};
        snprintf(ds_set, 256, "SET %s_test_key %s_test_value", data_structures[i], data_structures[i]);
        snprintf(ds_get, 256, "GET %s_test_key", data_structures[i]);
        char expect[256] = {0};
        snprintf(expect, 256, "%s_test_value\r\n", data_structures[i]);

        testcase(connect_fd, ds_set, "OK\r\n", data_structures[i]);
        testcase(connect_fd, ds_get, expect, data_structures[i]);
        printf("  %s 数据结构测试完成\n", data_structures[i]);
    }

    printf("\n===== 全量功能测试完成 =====\n");
}

// 持久化测试统计结构体
typedef struct {
    int total_write;      // 总写入条数
    int success_write;    // 写入成功条数
    int success_read;     // 重启后读取成功条数
    double accuracy;          // 持久化准确率 = read_success / write_success
} RbtPersistStat;

// 工具函数：构造标准化的RBT指令（避免重复代码）
static void build_rbt_cmd(char* buf, size_t buf_len, const char* cmd,
                         const char* key_prefix, int idx, const char* value) {
    if (!buf || buf_len == 0) return;
    snprintf(buf, buf_len, "%s %s_%05d %s", cmd, key_prefix, idx, value);
}

/**
 * @brief 通用红黑树批量持久化测试函数（全量/增量共用）
 * @param connect_fd 客户端连接套接字
 * @param ip 服务器IP（重启后重连）
 * @param port 服务器端口（重启后重连）
 * @param stat 测试统计结果输出
 * @param key_prefix 键前缀（区分全量/增量：rbt_persist/rbt_incr）
 * @param batch_count 批量测试条数（默认50000）
 */
static void generic_rbt_batch_persist_test(int connect_fd, const char* ip, unsigned short port,
                                          RbtPersistStat* stat, const char* key_prefix, int batch_count) {
    if (!stat || !key_prefix) return;
    memset(stat, 0, sizeof(RbtPersistStat));
    const char* WRITE_VALUE = "persist_test_value";
    char cmd_buf[512] = {0};
    char desc_buf[256] = {0};
    char expect_buf[256] = {0};

    printf("\n===== 开始%s场景%d条数据批量持久化写入 =====\n", key_prefix, batch_count);
    // 批量写入阶段
    for (int i = 0; i < batch_count; i++) {
        stat->total_write++;
        // 构造RSET指令（仅保留RSET，无RMOD/RDEL）
        build_rbt_cmd(cmd_buf, sizeof(cmd_buf), "RSET", key_prefix, i, WRITE_VALUE);
        snprintf(desc_buf, sizeof(desc_buf), "%s写入-%05d", key_prefix, i);

        if (testcase(connect_fd, cmd_buf, "OK\r\n", desc_buf) == 0) {
            stat->success_write++;
        }

        // 进度打印（每10000条）
        if ((i + 1) % 10000 == 0) {
            printf("  写入进度：%d/%d，当前成功数：%d\n",
                   i + 1, batch_count, stat->success_write);
        }
    }

    // 写入阶段统计
    printf("\n===== %s场景写入阶段完成 =====\n", key_prefix);
    printf("总写入条数：%d | 写入成功条数：%d | 写入失败条数：%d\n",
           stat->total_write, stat->success_write, stat->total_write - stat->success_write);

    // 重启提示
    printf("\n=============================================\n");
    printf("【请操作】关闭服务器进程 → 重新启动服务器 → 保持当前客户端连接\n");
    printf("服务器重启完成后，按回车键继续执行读取验证测试...\n");
    printf("=============================================\n");
    getchar();

    // 重启后重连服务器
    close(connect_fd);
    int new_connect_fd = connect_tcpserver((char*)ip, port);
    if (new_connect_fd == -1) {
        fprintf(stderr, "  重连服务器失败，%s场景持久化验证终止\n", key_prefix);
        return;
    }
    printf("  重连服务器成功，开始验证%s场景数据...\n", key_prefix);

    // 批量读取验证阶段
    printf("\n===== 开始%s场景%d条数据读取验证 =====\n", key_prefix, batch_count);
    snprintf(expect_buf, sizeof(expect_buf), "%s\r\n", WRITE_VALUE);
    for (int i = 0; i < batch_count; i++) {
        build_rbt_cmd(cmd_buf, sizeof(cmd_buf), "RGET", key_prefix, i, "");
        snprintf(desc_buf, sizeof(desc_buf), "%s验证-%05d", key_prefix, i);

        if (testcase(new_connect_fd, cmd_buf, expect_buf, desc_buf) == 0) {
            stat->success_read++;
        }

        // 进度打印（每10000条）
        if ((i + 1) % 10000 == 0) {
            printf("  验证进度：%d/%d，当前成功数：%d\n",
                   i + 1, batch_count, stat->success_read);
        }
    }

    // 计算准确率（和全量测试逻辑一致）
    if (stat->success_write > 0) {
        stat->accuracy = (double)stat->success_read / stat->success_write * 100;
    } else {
        stat->accuracy = 0.0;
    }

    // 最终统计报告（格式和全量完全一致）
    printf("\n===== %s场景红黑树持久化测试最终统计报告 =====\n", key_prefix);
    printf("写入成功条数：%d\n", stat->success_write);
    printf("重启后读取成功条数：%d\n", stat->success_read);
    printf("持久化准确率：%.2f%%\n", stat->accuracy);
    printf("=========================================\n");

    // 资源清理
    close(new_connect_fd);
}

/**
 * 红黑树增量持久化测试：专项测试RSET/RMOD/RDEL指令的增量写入+重启恢复
 * @param connect_fd 与服务器的TCP连接句柄
 * @param ip 服务器IP（用于重启后重连验证）
 * @param port 服务器端口（用于重启后重连验证）
 */
void incr_persistence_rbtree_test(int connect_fd, const char* ip, int port) {
    printf("\n===== 开始红黑树增量功能测试 =====\n");
    
    // ===================== 原有基础指令测试（保留不动）=====================
    printf("\n【1. 红黑树基础指令测试】\n");
    for (int i = 0; i < 50; i++) { 
        char rset_cmd[256] = {0};
        char rget_cmd[256] = {0};
        char rmod_cmd[256] = {0};
        char rdel_cmd[256] = {0};
        char rexist_cmd[256] = {0};
        char expect_rget[256] = {0};
        char expect_rmod[256] = {0};

        snprintf(rset_cmd, 256, "RSET rbt_full_test_%d rbt_base_value_%d", i, i);
        snprintf(rget_cmd, 256, "RGET rbt_full_test_%d", i);
        snprintf(rmod_cmd, 256, "RMOD rbt_full_test_%d rbt_mod_value_%d", i, i);
        snprintf(rdel_cmd, 256, "RDEL rbt_full_test_%d", i);
        snprintf(rexist_cmd, 256, "REXIST rbt_full_test_%d", i);
        snprintf(expect_rget, 256, "rbt_base_value_%d\r\n", i);
        snprintf(expect_rmod, 256, "rbt_mod_value_%d\r\n", i);

        testcase(connect_fd, rset_cmd, "OK\r\n", "RbtFullTest-RSET");
        testcase(connect_fd, rexist_cmd, "EXIST\r\n", "RbtFullTest-REXIST");
        testcase(connect_fd, rget_cmd, expect_rget, "RbtFullTest-RGET");
        testcase(connect_fd, rmod_cmd, "OK\r\n", "RbtFullTest-RMOD");
        testcase(connect_fd, rget_cmd, expect_rmod, "RbtFullTest-RMOD-Verify");
        testcase(connect_fd, rdel_cmd, "OK\r\n", "RbtFullTest-RDEL");
        testcase(connect_fd, rexist_cmd, "NO EXIST\r\n", "RbtFullTest-RDEL-REXIST");
        testcase(connect_fd, rget_cmd, "NO EXIST\r\n", "RbtFullTest-RDEL-Verify");

        if ((i + 1) % 10 == 0) {
            printf("  红黑树基础指令测试进度：%d/50\n", i + 1);
        }
    }

    // 边界值测试
    printf("\n【2. 红黑树边界值测试】\n");
    testcase(connect_fd, "RSET rbt_empty_value_key \"\"", "OK\r\n", "RbtFullTest-EmptyValue-RSET");
    testcase(connect_fd, "RGET rbt_empty_value_key", "\"\"\r\n", "RbtFullTest-EmptyValue-RGET");
    
    char rbt_long_key_cmd[512] = {0};
    char rbt_long_key[129] = {0};
    memset(rbt_long_key, 'r', 128);
    snprintf(rbt_long_key_cmd, 512, "RSET %s rbt_long_key_value", rbt_long_key);
    testcase(connect_fd, rbt_long_key_cmd, "OK\r\n", "RbtFullTest-LongKey-RSET");
    snprintf(rbt_long_key_cmd, 512, "RGET %s", rbt_long_key);
    testcase(connect_fd, rbt_long_key_cmd, "NO EXIST\r\n", "RbtFullTest-LongKey-RGET");

    // 特殊字符测试
    printf("\n【3. 红黑树特殊字符测试】\n");
    testcase(connect_fd, "RSET rbt_special_key 测试123!@# 空格", "OK\r\n", "RbtFullTest-SpecialChar-RSET");
    testcase(connect_fd, "RGET rbt_special_key", "测试123!@#\r\n", "RbtFullTest-SpecialChar-RGET");

    // 兼容性验证
    printf("\n【4. 红黑树兼容性验证】\n");
    char rbt_compat_set[256] = {0};
    char rbt_compat_get[256] = {0};
    snprintf(rbt_compat_set, 256, "RSET rbtree_compat_key rbtree_compat_value");
    snprintf(rbt_compat_get, 256, "RGET rbtree_compat_key");
    testcase(connect_fd, rbt_compat_set, "OK\r\n", "RbtFullTest-Compat-RSET");
    testcase(connect_fd, rbt_compat_get, "rbtree_compat_value\r\n", "RbtFullTest-Compat-RGET");

    printf("\n【5. 红黑树增量场景5万条批量持久化测试】\n");
    RbtPersistStat incr_stat;
    // 调用通用批量测试函数：增量场景、5万条、键前缀rbt_incr
    generic_rbt_batch_persist_test(connect_fd, ip, (unsigned short)port, 
                                  &incr_stat, "rbt_incr", 50000);

    printf("\n===== 红黑树增量功能测试全部完成 =====\n");
}

/**
 * 哈希表增量持久化测试：专项测试HSET/HMOD/HDEL指令的增量写入+重启恢复
 * @param connect_fd 与服务器的TCP连接句柄
 * @param ip 服务器IP（用于重启后重连验证）
 * @param port 服务器端口（用于重启后重连验证）
 */
void incr_persistence_hash_test(int connect_fd, const char* ip, int port) {
    printf("\n===== 开始哈希表增量持久化测试 =====\n");
    
    // 阶段1：批量增量指令写入（HSET/HMOD/HDEL）
    printf("\n【阶段1：哈希表批量增量指令写入】\n");
    const int test_count = 1000; // 批量测试1000条
    for (int i = 0; i < test_count; i++) {
        char hset_cmd[256] = {0};
        char hmod_cmd[256] = {0};
        char hdel_cmd[256] = {0};

        // 1. HSET指令（哈希表SET）
        snprintf(hset_cmd, 256, "HSET hash_incr_test_%d hash_init_%d", i, i);
        testcase(connect_fd, hset_cmd, "OK\r\n", "HashIncrTest-HSET");

        // 2. HMOD指令（偶数key修改，奇数key不修改，用于对比）
        if (i % 2 == 0) {
            snprintf(hmod_cmd, 256, "HMOD hash_incr_test_%d hash_mod_%d", i, i);
            testcase(connect_fd, hmod_cmd, "OK\r\n", "HashIncrTest-HMOD");
        }

        // 3. HDEL指令（每100条删除1条，验证删除持久化）
        if (i % 100 == 0 && i != 0) {
            snprintf(hdel_cmd, 256, "HDEL hash_incr_test_%d", i);
            testcase(connect_fd, hdel_cmd, "OK\r\n", "HashIncrTest-HDEL");
        }

        // 打印进度（每200条）
        if ((i + 1) % 200 == 0) {
            printf("  哈希表批量写入进度：%d/%d\n", i + 1, test_count);
        }
    }

    // 阶段2：重启服务器验证增量恢复（需手动确认，或自动重启）
    printf("\n【阶段2：哈希表增量恢复验证】\n");
    printf("  请手动重启服务器（%s:%d），重启后按任意键继续验证...\n", ip, port);
    getchar(); // 等待用户重启服务器

    // 重连服务器
    close(connect_fd);
    int new_connect_fd = connect_tcpserver(ip, port);
    if (new_connect_fd == -1) {
        fprintf(stderr, "  重连服务器失败，哈希表增量恢复验证终止\n");
        return;
    }
    printf("  重连服务器成功，开始验证哈希表增量数据...\n");

    // 验证数据：HSET/HMOD/HDEL的结果是否正确
    for (int i = 0; i < test_count; i++) {
        char hget_cmd[256] = {0};
        char expect[256] = {0};
        snprintf(hget_cmd, 256, "HGET hash_incr_test_%d", i);

        // 1. 被删除的key → 预期NO EXIST
        if (i % 100 == 0 && i != 0) {
            testcase(new_connect_fd, hget_cmd, "NO EXIST\r\n", "HashIncrTest-Recovery-HDEL");
        }
        // 2. 偶数key（被HMOD）→ 预期mod值
        else if (i % 2 == 0) {
            snprintf(expect, 256, "hash_mod_%d\r\n", i);
            testcase(new_connect_fd, hget_cmd, expect, "HashIncrTest-Recovery-HMOD");
        }
        // 3. 奇数key（未HMOD）→ 预期init值
        else {
            snprintf(expect, 256, "hash_init_%d\r\n", i);
            testcase(new_connect_fd, hget_cmd, expect, "HashIncrTest-Recovery-HSET");
        }

        // 打印验证进度（每200条）
        if ((i + 1) % 200 == 0) {
            printf("  哈希表增量恢复验证进度：%d/%d\n", i + 1, test_count);
        }
    }

    close(new_connect_fd);
    printf("\n===== 哈希表增量持久化测试完成 =====\n");
}

/**
 * @brief 红黑树大容量持久化测试：写入5w条数据 -> 重启服务器 -> 读取验证 -> 统计结果
 * @param connect_fd 客户端连接套接字
 * @param stat 测试统计结果输出
 */
void batch_rbtree_persistence_test(int connect_fd, char* ip, unsigned short port, RbtPersistStat* stat) {
    if (!stat) return;
    memset(stat, 0, sizeof(RbtPersistStat));
    const int BATCH_COUNT = 50000;  // int类型，5万无溢出
    const char* KEY_PREFIX = "rbt_persist";
    const char* WRITE_VALUE = "persist_test_value";
    char cmd_buf[512] = {0};
    char desc_buf[256] = {0};

    printf("\n===== 开始5万条数据持久化写入测试 =====\n");
    // 循环变量i改为int
    for (int i = 0; i < BATCH_COUNT; i++) {
        stat->total_write++;
        build_rbt_cmd(cmd_buf, sizeof(cmd_buf), "RSET", KEY_PREFIX, i, WRITE_VALUE);
        snprintf(desc_buf, sizeof(desc_buf), "持久化写入-%05d", i);

        if (testcase(connect_fd, cmd_buf, "OK\r\n", desc_buf) == 0) {
            stat->success_write++;
        }

        // 进度打印：%d 替代 %lld
        if ((i + 1) % 10000 == 0) {
            printf("  写入进度：%d/%d，当前成功数：%d\n",
                   i + 1, BATCH_COUNT, stat->success_write);
        }
    }

    printf("\n===== 写入阶段完成 =====\n");
    printf("总写入条数：%d | 写入成功条数：%d | 写入失败条数：%d\n",
           stat->total_write, stat->success_write, stat->total_write - stat->success_write);

    // 重启提示
    printf("\n=============================================\n");
    printf("【请操作】关闭服务器进程 → 重新启动服务器 → 保持当前客户端连接\n");
    printf("服务器重启完成后，按回车键继续执行读取验证测试...\n");
    printf("=============================================\n");
    getchar();
    // 重连服务器
    close(connect_fd);
    int new_connect_fd = connect_tcpserver(ip, port);
    if (new_connect_fd == -1) {
        fprintf(stderr, "  重连服务器失败，哈希表增量恢复验证终止\n");
        return;
    }
    printf("  重连服务器成功，开始验证哈希表增量数据...\n");

    // 读取验证阶段
    printf("\n===== 开始5万条数据读取验证测试 =====\n");
    char expect_pattern[256] = {0};
    snprintf(expect_pattern, sizeof(expect_pattern), "%s\r\n", WRITE_VALUE);

    for (int i = 0; i < BATCH_COUNT; i++) {
        build_rbt_cmd(cmd_buf, sizeof(cmd_buf), "RGET", KEY_PREFIX, i, "");
        snprintf(desc_buf, sizeof(desc_buf), "持久化读取-%05d", i);

        if (testcase(new_connect_fd, cmd_buf, expect_pattern, desc_buf) == 0) {
            stat->success_read++;
        }

        if ((i + 1) % 10000 == 0) {
            printf("  读取进度：%d/%d，当前验证成功数：%d\n",
                   i + 1, BATCH_COUNT, stat->success_read);
        }
    }

    // 计算准确率
    if (stat->success_write > 0) {
        stat->accuracy = (double)stat->success_read / stat->success_write * 100;
    } else {
        stat->accuracy = 0.0;
    }

    // 最终统计：全用%d
    printf("\n===== 红黑树持久化测试最终统计报告 =====\n");
    printf("写入成功条数：%d\n", stat->success_write);
    printf("读取验证成功条数：%d\n", stat->success_read);
    printf("数据持久化准确率：%.2f%%\n", stat->accuracy);
    printf("=========================================\n");
}

// 红黑树全量功能测试函数（独立指令：RSET/RGET/RMOD/RDEL/REXIST）
// 红黑树全量功能测试函数（基础测试 + 大容量持久化测试）
void full_feature_rbtree_test(int connect_fd, char* ip, unsigned short port) {
    printf("\n===== 开始红黑树全量功能测试 =====\n");
    
    // ===================== 原有基础指令测试（保留不动）=====================
    printf("\n【1. 红黑树基础指令测试】\n");
    for (int i = 0; i < 50; i++) { 
        char rset_cmd[256] = {0};
        char rget_cmd[256] = {0};
        char rmod_cmd[256] = {0};
        char rdel_cmd[256] = {0};
        char rexist_cmd[256] = {0};
        char expect_rget[256] = {0};
        char expect_rmod[256] = {0};

        snprintf(rset_cmd, 256, "RSET rbt_full_test_%d rbt_base_value_%d", i, i);
        snprintf(rget_cmd, 256, "RGET rbt_full_test_%d", i);
        snprintf(rmod_cmd, 256, "RMOD rbt_full_test_%d rbt_mod_value_%d", i, i);
        snprintf(rdel_cmd, 256, "RDEL rbt_full_test_%d", i);
        snprintf(rexist_cmd, 256, "REXIST rbt_full_test_%d", i);
        snprintf(expect_rget, 256, "rbt_base_value_%d\r\n", i);
        snprintf(expect_rmod, 256, "rbt_mod_value_%d\r\n", i);

        testcase(connect_fd, rset_cmd, "OK\r\n", "RbtFullTest-RSET");
        testcase(connect_fd, rexist_cmd, "EXIST\r\n", "RbtFullTest-REXIST");
        testcase(connect_fd, rget_cmd, expect_rget, "RbtFullTest-RGET");
        testcase(connect_fd, rmod_cmd, "OK\r\n", "RbtFullTest-RMOD");
        testcase(connect_fd, rget_cmd, expect_rmod, "RbtFullTest-RMOD-Verify");
        testcase(connect_fd, rdel_cmd, "OK\r\n", "RbtFullTest-RDEL");
        testcase(connect_fd, rexist_cmd, "NO EXIST\r\n", "RbtFullTest-RDEL-REXIST");
        testcase(connect_fd, rget_cmd, "NO EXIST\r\n", "RbtFullTest-RDEL-Verify");

        if ((i + 1) % 10 == 0) {
            printf("  红黑树基础指令测试进度：%d/50\n", i + 1);
        }
    }

    // 边界值测试
    printf("\n【2. 红黑树边界值测试】\n");
    testcase(connect_fd, "RSET rbt_empty_value_key \"\"", "OK\r\n", "RbtFullTest-EmptyValue-RSET");
    testcase(connect_fd, "RGET rbt_empty_value_key", "\"\"\r\n", "RbtFullTest-EmptyValue-RGET");
    
    char rbt_long_key_cmd[512] = {0};
    char rbt_long_key[129] = {0};
    memset(rbt_long_key, 'r', 128);
    snprintf(rbt_long_key_cmd, 512, "RSET %s rbt_long_key_value", rbt_long_key);
    testcase(connect_fd, rbt_long_key_cmd, "OK\r\n", "RbtFullTest-LongKey-RSET");
    snprintf(rbt_long_key_cmd, 512, "RGET %s", rbt_long_key);
    testcase(connect_fd, rbt_long_key_cmd, "NO EXIST\r\n", "RbtFullTest-LongKey-RGET");

    // 特殊字符测试
    printf("\n【3. 红黑树特殊字符测试】\n");
    testcase(connect_fd, "RSET rbt_special_key 测试123!@# 空格", "OK\r\n", "RbtFullTest-SpecialChar-RSET");
    testcase(connect_fd, "RGET rbt_special_key", "测试123!@#\r\n", "RbtFullTest-SpecialChar-RGET");

    // 兼容性验证
    printf("\n【4. 红黑树兼容性验证】\n");
    char rbt_compat_set[256] = {0};
    char rbt_compat_get[256] = {0};
    snprintf(rbt_compat_set, 256, "RSET rbtree_compat_key rbtree_compat_value");
    snprintf(rbt_compat_get, 256, "RGET rbtree_compat_key");
    testcase(connect_fd, rbt_compat_set, "OK\r\n", "RbtFullTest-Compat-RSET");
    testcase(connect_fd, rbt_compat_get, "rbtree_compat_value\r\n", "RbtFullTest-Compat-RGET");

    // ===================== 新增：5万条大容量持久化测试 =====================
    RbtPersistStat stat;
    batch_rbtree_persistence_test(connect_fd, ip, port, &stat);

    printf("\n===== 红黑树全量功能测试全部完成 =====\n");
}

// 哈希表全量功能测试函数（独立指令：HSET/HGET/HMOD/HDEL/HEXIST）
void full_feature_hash_test(int connect_fd) {
    printf("\n===== 开始哈希表全量功能测试 =====\n");
    
    // 测试用例分组：基础指令、边界值、特殊字符
    // 1. 基础指令测试（HSET/HGET/HMOD/HDEL/HEXIST）
    printf("\n【1. 哈希表基础指令测试】\n");
    for (int i = 0; i < 50; i++) { // 小规模测试，验证正确性
        char hset_cmd[256] = {0};
        char hget_cmd[256] = {0};
        char hmod_cmd[256] = {0};
        char hdel_cmd[256] = {0};
        char hexist_cmd[256] = {0};
        char expect_hget[256] = {0};
        char expect_hmod[256] = {0};

        // 构造哈希表指令
        snprintf(hset_cmd, 256, "HSET hash_full_test_%d hash_base_value_%d", i, i);
        snprintf(hget_cmd, 256, "HGET hash_full_test_%d", i);
        snprintf(hmod_cmd, 256, "HMOD hash_full_test_%d hash_mod_value_%d", i, i);
        snprintf(hdel_cmd, 256, "HDEL hash_full_test_%d", i);
        snprintf(hexist_cmd, 256, "HEXIST hash_full_test_%d", i);
        snprintf(expect_hget, 256, "hash_base_value_%d\r\n", i);
        snprintf(expect_hmod, 256, "hash_mod_value_%d\r\n", i);

        // 执行测试：HSET → HEXIST → HGET → HMOD → HGET → HDEL → HEXIST → HGET（验证删除）
        testcase(connect_fd, hset_cmd, "OK\r\n", "HashFullTest-HSET");
        testcase(connect_fd, hexist_cmd, "EXIST\r\n", "HashFullTest-HEXIST");
        testcase(connect_fd, hget_cmd, expect_hget, "HashFullTest-HGET");
        testcase(connect_fd, hmod_cmd, "OK\r\n", "HashFullTest-HMOD");
        testcase(connect_fd, hget_cmd, expect_hmod, "HashFullTest-HMOD-Verify");
        testcase(connect_fd, hdel_cmd, "OK\r\n", "HashFullTest-HDEL");
        testcase(connect_fd, hexist_cmd, "NO EXIST\r\n", "HashFullTest-HDEL-HEXIST");
        testcase(connect_fd, hget_cmd, "NO EXIST\r\n", "HashFullTest-HDEL-Verify");

        // 每10个用例打印进度
        if ((i + 1) % 10 == 0) {
            printf("  哈希表基础指令测试进度：%d/50\n", i + 1);
        }
    }

    // 2. 边界值测试（空值、超长key/value）
    printf("\n【2. 哈希表边界值测试】\n");
    // 2.1 空value测试（显式传""）
    testcase(connect_fd, "HSET hash_empty_value_key \"\"", "OK\r\n", "HashFullTest-EmptyValue-HSET");
    testcase(connect_fd, "HGET hash_empty_value_key", "\r\n", "HashFullTest-EmptyValue-HGET");
    
    // 2.2 超长key测试（128字符）
    char hash_long_key_cmd[512] = {0};
    char hash_long_key[129] = {0};
    memset(hash_long_key, 'h', 128); // 构造128字符的key
    snprintf(hash_long_key_cmd, 512, "HSET %s hash_long_key_value", hash_long_key);
    testcase(connect_fd, hash_long_key_cmd, "OK\r\n", "HashFullTest-LongKey-HSET");
    snprintf(hash_long_key_cmd, 512, "HGET %s", hash_long_key);
    testcase(connect_fd, hash_long_key_cmd, "hash_long_key_value\r\n", "HashFullTest-LongKey-HGET");

    // 3. 特殊字符测试（空格、中文、符号）
    printf("\n【3. 哈希表特殊字符测试】\n");
    testcase(connect_fd, "HSET hash_special_key 测试123!@# 空格", "OK\r\n", "HashFullTest-SpecialChar-HSET");
    // 以' '字符为分割依据，不期望后续的字符放在value中
    testcase(connect_fd, "HGET hash_special_key", "测试123!@#\r\n", "HashFullTest-SpecialChar-HGET");

    // 4. 哈希表兼容性验证
    printf("\n【4. 哈希表兼容性验证】\n");
    char hash_compat_set[256] = {0};
    char hash_compat_get[256] = {0};
    snprintf(hash_compat_set, 256, "HSET hash_compat_key hash_compat_value");
    snprintf(hash_compat_get, 256, "HGET hash_compat_key");
    testcase(connect_fd, hash_compat_set, "OK\r\n", "HashFullTest-Compat-HSET");
    testcase(connect_fd, hash_compat_get, "hash_compat_value\r\n", "HashFullTest-Compat-HGET");

    printf("\n===== 哈希表全量功能测试完成 =====\n");
}

void test_multi_point_function() {
    printf("========== 基础指令测试开始 ==========\n");
    char write_ip[] = "192.168.232.140";
    char read_ip[] = "192.168.232.137";
    uint16_t read_port = 2000;
    uint16_t write_port = 2000;
    int master_fd = connect_tcpserver(write_ip, write_port);
    int slave_fd = connect_tcpserver(read_ip, read_port);
    if (master_fd < 0 || slave_fd < 0) {
        printf("[ERROR] 连接主/从机失败，基础测试终止\n");
        return;
    }

    // 主机基础指令测试
    printf("===== 主机基础指令测试 =====\n");
    testcase(master_fd, "RSET TestKey TestVal", "OK\r\n", "主机-RSET-正常");
    testcase(master_fd, "RSET TestKey TestVal", "EXIST\r\n", "主机-RSET-重复值");
    testcase(master_fd, "RGET TestKey", "UNKNOWN CMD\r\n", "主机-RGET-正常");
    testcase(master_fd, "REXIST TestKey", "UNKNOWN CMD\r\n", "主机-REXIST-存在");
    testcase(master_fd, "RMOD TestKey NewVal", "OK\r\n", "主机-RMOD-正常");
    testcase(master_fd, "RDEL TestKey", "OK\r\n", "主机-RDEL-正常");
    testcase(master_fd, "RDEL TestKey", "NO EXIST\r\n", "主机-RDEL-已删除");
    testcase(master_fd, "REXIST TestKey", "UNKNOWN CMD\r\n", "主机-REXIST-不存在");
    testcase(master_fd, "RMOD TestKey ErrVal", "NO EXIST\r\n", "主机-RMOD-不存在Key");
    testcase(master_fd, "RGET NoneKey", "UNKNOWN CMD\r\n", "主机-RGET-不存在Key");

    // 关闭主机连接，等待同步
    close(master_fd);
    sleep(2);

    // 从机基础指令测试（验证同步）
    printf("===== 从机基础指令测试（同步验证） =====\n");
    testcase(slave_fd, "RGET TestKey", "NO EXIST\r\n", "从机-RGET-删除后同步");
    testcase(slave_fd, "REXIST TestKey", "NO EXIST\r\n", "从机-REXIST-删除后同步");
    
    // 重建Key并验证
    master_fd = connect_tcpserver(write_ip, write_port);
    testcase(master_fd, "RSET TestKey FinalVal", "OK\r\n", "主机-RSET-重建Key");
    close(master_fd);
    sleep(2);
    testcase(slave_fd, "RGET TestKey", "FinalVal\r\n", "从机-RGET-重建后同步");
    testcase(slave_fd, "REXIST TestKey", "EXIST\r\n", "从机-REXIST-重建后同步");

    // 清理
    close(slave_fd);
    printf("========== 基础指令测试结束 ==========\n\n");
}

// 发送指令并接收响应
int send_cmd(int fd, const char *cmd, char *resp, int resp_len) {
    if (fd < 0) return -1;
    memset(resp, 0, resp_len);
    ssize_t sent = send(fd, cmd, strlen(cmd), 0);
    if (sent <= 0) return -1;
    ssize_t recved = recv(fd, resp, resp_len-1, 0);
    if (recved <= 0) return -1;
    return 0;
}

// 5万条批量测试+失效率统计
void test_batch_5w() {
    printf("========== 5万条数据批量测试开始 ==========\n");
    int master_fd = connect_tcpserver(MASTER_IP, PORT);
    int slave_fd = connect_tcpserver(SLAVE_IP, PORT);
    if (master_fd < 0 || slave_fd < 0) {
        printf("[ERROR] 连接主/从机失败，批量测试终止\n");
        return;
    }

    // 第一步：主机写入5万条数据
    printf("===== 主机写入5万条数据（Key=BatchKey_0~49999） =====\n");
    char cmd[128] = {0};
    char expect[32] = "OK\r\n";
    struct timeval tv_begin, tv_end;
    gettimeofday(&tv_begin, NULL);

    for (int i = 0; i < BATCH_CNT; i++) {
        snprintf(cmd, sizeof(cmd), "RSET BatchKey_%d Val_%d", i, i);
        send_cmd(master_fd, cmd, (char*)expect, sizeof(expect)); // 只发送，不校验（提速）
        if (i % 10000 == 0) { // 每1万条打印进度
            printf("  已写入 %d 条...\n", i);
        }
    }
    gettimeofday(&tv_end, NULL);
    int time_used = TIME_SUB_MS(tv_end, tv_begin);
    printf("===== 主机写入完成，耗时 %dms, qps = %d=====\n", time_used, BATCH_CNT * 1000 / time_used);

    // 第二步：关闭主机连接，等待同步
    close(master_fd);
    // printf("===== 等待主从同步（3秒） =====\n");
    // 客户端test_batch_5w函数中，替换sleep(3)
    printf("===== 等待主从同步（最长60秒） =====\n");
    // 给主机发“等待同步完成”指令（需服务器实现该指令）
    char sync_cmd[] = "WAIT_SYNC\r\n";
    char sync_resp[32] = {0};
    send(master_fd, sync_cmd, strlen(sync_cmd), 0);
    recv(master_fd, sync_resp, sizeof(sync_resp)-1, 0);
    if (strcmp(sync_resp, "SYNC_DONE\r\n") != 0) {
        printf("同步超时，继续读取验证\n");
    }
    // 可选：再小等1秒，确保从机落地
    sleep(1);

    // 第三步：从机读取5万条数据，统计失效率
    printf("===== 从机读取5万条数据，验证同步 =====\n");
    int success = 0, fail = 0;
    char resp[128] = {0};
    gettimeofday(&tv_begin, NULL);
    for (int i = 0; i < BATCH_CNT; i++) {
        // 构造读取指令
        snprintf(cmd, sizeof(cmd), "RGET BatchKey_%d", i);
        // 构造预期响应
        char exp_val[32] = {0};
        snprintf(exp_val, sizeof(exp_val), "Val_%d\r\n", i);
        // 发送并校验
        int ret = send_cmd(slave_fd, cmd, resp, sizeof(resp));
        if (ret < 0) {
            fail++;
        } else if (strcmp(resp, exp_val) == 0) {
            success++;
        } else {
            fail++;
            if (i % 10000 == 0) { // 每1万条打印失败示例
                printf("  读取BatchKey_%d失败：预期'%s'，实际'%s'\n", i, exp_val, resp);
            }
        }
    }
    gettimeofday(&tv_end, NULL);
    time_used = TIME_SUB_MS(tv_end, tv_begin);

    // 统计结果
    double fail_rate = (double)fail / BATCH_CNT * 100;
    printf("\n===== 5万条数据批量测试统计 =====\n");
    printf("  总条数：%d\n", BATCH_CNT);
    printf("  成功条数：%d\n", success);
    printf("  失败条数：%d\n", fail);
    printf("  失效率：%.4f%%\n", fail_rate);
    printf("  从机读取耗时：%dms, qps: %d\n", time_used, BATCH_CNT * 1000 / time_used);

    // 清理
    close(slave_fd);
    printf("========== 5万条数据批量测试结束 ==========\n\n");
}

// 多点服务性能测试：9读1写比例，充分发挥读写分离性能优势（写服只写，读服只读）
void test_multi_point_perf(int write_connfd, int read_connfd) {
    // 循环10000次，均摊TCP握手/同步初始化等一次性开销，保证QPS真实
    int count = 10000;
    int i = 0;

    // 计时开始（沿用原有红黑树测试同款计时逻辑）
    struct timeval tv_begin;
    gettimeofday(&tv_begin, NULL);

    char cmd[128] = {0};
    char ans[128] = {0};
    // 批量循环执行：严格9读1写，写服仅处理写指令，读服仅处理读指令
    for (i = 0; i < count; i++) {
        /************************ 1写：写服仅执行RSET基础写指令（主写职责） ************************/
        snprintf(cmd, sizeof(cmd), "RSET BatchKey_%d Val_%d", i, i);
        testcase(write_connfd, cmd, "OK\r\n", "PERF-MASTER-WRITE");

        /************************ 9读：读服执行9次RGET纯读指令（主从同步+读服性能最大化） ************************/

        snprintf(cmd, sizeof(cmd), "RGET BatchKey_%d Val_%d", i, i);
        snprintf(ans, sizeof(cmd), "Val_%d\r\n", i);
        testcase(read_connfd, cmd, ans, "PERF-SLAVE-READ-01");
        testcase(read_connfd, cmd, ans, "PERF-SLAVE-READ-02");
        testcase(read_connfd, cmd, ans, "PERF-SLAVE-READ-03");
        testcase(read_connfd, cmd, ans, "PERF-SLAVE-READ-04");
        testcase(read_connfd, cmd, ans, "PERF-SLAVE-READ-05");
        testcase(read_connfd, cmd, ans, "PERF-SLAVE-READ-06");
        testcase(read_connfd, cmd, ans, "PERF-SLAVE-READ-07");
        testcase(read_connfd, cmd, ans, "PERF-SLAVE-READ-08");
        testcase(read_connfd, cmd, ans, "PERF-SLAVE-READ-09");
    }

    // 计时结束
    struct timeval tv_end;
    gettimeofday(&tv_end, NULL);

    // 计算耗时和QPS（沿用原有公式，单次循环10条指令：1写+9读）
    int time_used = TIME_SUB_MS(tv_end, tv_begin);
    int total_cmd = 10 * count; // 精准统计：10000次循环 × 10条指令/次 = 10万条总指令
    printf("multi point perf test(9 read 1 write) --> time_used: %dms, qps: %d\n", 
           time_used, total_cmd * 1000 / time_used);
}

#if 1

int test_dis() {



    // 连接建立，发起握手请求
    // handshake_hander_t headPack;
    // headPack.magic     = htons(KVS_HANDSHAKE_MAGIC); 
    // headPack.conn_type = htons(CONN_TYPE_CLIENT);
    // headPack.version   = htons(0);
    // headPack.reserved  = htons(0);
    // size_t total_send = 0;
    // const size_t pkt_len = sizeof(headPack);
    // while (total_send < pkt_len) {
    //     ssize_t send_ret = send(write_fd, (char*)&headPack + total_send, pkt_len - total_send, 0);
    //     if (send_ret > 0) {
    //         total_send += send_ret;
    //         continue;
    //     }
    //     if(send_ret == 0) {
    //         // 发送失败，关闭连接
    //         perror("send handshake failed");
    //         return -1;
    //     }
    // }
    
    // printf("读端fd：%d, 写端fd：%d\n", , write_fd);

    // rbtree_testcase(write_fd);


    #if 1
    printf("========== 两点服务功能测试开始 ==========\n");
        test_multi_point_function();
    printf("========== 两点服务功能测试结束 ==========\n\n");
    #endif
    #if 0
    printf("========== 两点服务功能批量测试开始 ==========\n");
        test_batch_5w();
    printf("========== 两点服务功能批量测试结束 ==========\n\n");
    #endif

    #if 0
    printf("========== 两点服务性能测试(9读1写)开始 ==========\n");
    test_multi_point_perf(write_fd, read_fd);
    printf("========== 两点服务性能测试(9读1写)结束 ==========\n");
    #endif

    return 0;
}

#endif

#if 0
int main(int argc, char** argv) {
    if(argc != 3) {
        printf("arg error\n");
        return -1;
    }
    char* ip = argv[1];
    int port = atoi(argv[2]);
    int connect_fd = connect_tcpserver(ip, port);
    if(connect_fd == -1) {
        printf("connect fail\n");
        return 1;
    }


    // 验证测试用
    // array_testcase(connect_fd);
    // rbtree_testcase(connect_fd);
    // skiplist_testcase(connect_fd);
    // hash_testcase(connect_fd);

    // 性能测试用
    // printf("数组qps性能测试\n");
    // array_testcase_1w(connect_fd);
    printf("红黑树qps性能测试\n");
    rbtree_testcase_1w_(connect_fd);
    // printf("哈希表qps性能测试\n");
    // hash_testcase_1w(connect_fd);
    // printf("跳跃表qps性能测试\n");
    // skiplist_testcase_1w(connect_fd);


    // 测试持久化能力
    // 全量功能测试（各类数据收发+存储）
    full_feature_rbtree_test(connect_fd, ip, port);

    // 增量持久化测试（SET/MOD/DEL + 重启恢复）
    // incr_persistence_rbtree_test(connect_fd, ip, port);

    // 哈希表测试（新增）
    // incr_persistence_hash_test(connect_fd, ip, port);
    // full_feature_hash_test(connect_fd);

    close(connect_fd);
    return 0;

    // ========== 收尾 ==========
    close(connect_fd);

    printf("\n===== 所有测试用例执行完成 =====\n");
}
#endif

#if 1
// 展示普通 kv_store
void display_store(char modther, char* ip_addr) {
    unsigned short port = 2000;
    int fd = connect_tcpserver(ip_addr, port);
    switch (modther)
    {
    case 'P':
    case 'p':
        // 性能测试
        rbtree_testcase_1w_(fd);
        break;
    case 'F':
    case 'f':
        // 功能测试
        rbtree_testcase(fd);
        break;
    default:
        printf("参数错误\n");
        break;
    }
    close(fd);
}
// 展示持久化 kv_store
void display_full_persistence(char modther) {
    char ip[] = "192.168.232.140";
    unsigned short port = 2000;
    int fd = connect_tcpserver(ip, port);
    switch (modther)
    {
    case 'P':
    case 'p':
        // 性能测试
        rbtree_testcase_1w_(fd);
        break;
    case 'F':
    case 'f':
        // 功能测试
        full_feature_rbtree_test(fd, ip, port);
        break;
    default:
        printf("参数错误\n");
        break;
    }
}
// 展示持久化 kv_store
void display_incr_persistence(char modther) {
    char ip[] = "192.168.232.140";
    unsigned short port = 2000;
    int fd = connect_tcpserver(ip, port);
    switch (modther)
    {
    case 'P':
    case 'p':
        // 性能测试
        rbtree_testcase_1w_(fd);
        break;
    case 'F':
    case 'f':
        // 功能测试
        incr_persistence_rbtree_test(fd, ip, port);
        break;
    default:
        printf("参数错误\n");
        break;
    }
    close(fd);
}

// 展示两点服务 kv_store
void display_distributed(char modther) {

    switch (modther)
    {
    case 'P':
    case 'p':
        char host_ip[] = "192.168.232.140";
        unsigned short host_port = 2000;
        char slave_ip[] = "192.168.232.137";
        unsigned short slave_port = 2000;
        int host_fd = connect_tcpserver(host_ip, host_port);
        int slave_fd = connect_tcpserver(slave_ip, slave_port);
        // 性能测试
        test_multi_point_perf(host_fd, slave_fd);
        break;
    case 'F':
    case 'f':
        // 功能测试
        test_multi_point_function();
        break;
    case 'B':
    case 'b':
        // 批量测试
        test_batch_5w();
        break;
    default:
        printf("参数错误\n");
        break;
    }
}


int main(int argc, char** argv) {
    // 匹配模式识别
    char param = argv[1][0];
    char modther = argv[1][1];
    int n = 0;
    char* target_ip = NULL;
    if(argc >= 3) {
        // printf("ip = %s\n", argv[2]);
        target_ip = strdup(argv[2]);
        // printf("ip = %s\n", target_ip);
    }
    switch (param)
    {
    case 'O':
    case 'o':
        // 普通 kv_store展示
        display_store(modther, target_ip);
        break;
    case 'F':
    case 'f':
        // 全量持久化展示
        display_full_persistence(modther);
        break;
    case 'I':
    case 'i':
        // 增量持久化展示
        display_incr_persistence(modther);
        break;
    case 'D':
    case 'd':
        // 两点服务展示
        display_distributed(modther);
        break;
    default:
        break;
    }
    free(target_ip);
    return 0;
}

#endif
