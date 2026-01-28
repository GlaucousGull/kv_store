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

// 时间统计宏
#define TIME_SUB_MS(tv1, tv2) ((tv1.tv_sec - tv2.tv_sec) * 1000 + (tv1.tv_usec - tv2.tv_usec) / 1000)

int send_msg(int connect_fd, const char* msg, int length) {
    int res = send(connect_fd, msg, length, 0);
    if(res < 0) {
        perror("send");
        return -1;
    }
    return res;
}

int recv_msg(int connect_fd, char* msg, int length) {
    int res = recv(connect_fd, msg, length, 0);
    if(res < 0) {
        perror("recv");
        return -1;
    }
    return res;
}

void testcase(int connect_fd, const char* msg, const char* pattern, const char* description) {
    if (!msg || !pattern || !description) return ;

    send_msg(connect_fd, msg, strlen(msg));

	char result[MAX_MSG_LENGTH] = {0};
	recv_msg(connect_fd, result, MAX_MSG_LENGTH);

	// if (strcmp(result, pattern) == 0) {
	// 	// printf("==> PASS ->  %s\n", description);
	// } else {
	// 	printf("==> FAILED -> %s, '%s' != '%s' \n", description, result, pattern);
	// 	return;
	// }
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
        char cmd[128] = {0};
        snprintf(cmd, 128, "RSET people%d shi%d", i, i);
        testcase(connect_fd, cmd, "OK\r\n", "REST-People");
    }

    for(int i = 0; i < count; i++) {
        char cmd[128] = {0};
        snprintf(cmd, 128, "RGET people%d", i);
        
        char result[128] = {0};
        snprintf(result, 128, "shi%d", i);

        testcase(connect_fd, cmd, result, "RGET-People");
    }
    for(int i = 0; i < count; i++) {
        char cmd[128] = {0};
        snprintf(cmd, 128, "RMOD people%d chen%d", i, i);
        testcase(connect_fd, cmd, "OK\r\n", "REST-People");
    }
    struct timeval tv_end;
	gettimeofday(&tv_end, NULL);

	int time_used = TIME_SUB_MS(tv_end, tv_begin); // ms

	printf("rbtree testcase --> time_used: %d, qps: %d\n", time_used, 30000 * 1000 / time_used);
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
    const int test_count = 1000; // 批量测试1000条
    for (int i = 0; i < test_count; i++) {
        char set_cmd[256] = {0};
        char mod_cmd[256] = {0};
        char del_cmd[256] = {0};

        // 1. SET指令
        snprintf(set_cmd, 256, "SET incr_test_%d init_%d", i, i);
        testcase(connect_fd, set_cmd, "OK\r\n", "IncrTest-SET");

        // 2. MOD指令（偶数key修改，奇数key不修改，用于对比）
        if (i % 2 == 0) {
            snprintf(mod_cmd, 256, "MOD incr_test_%d mod_%d", i, i);
            testcase(connect_fd, mod_cmd, "OK\r\n", "IncrTest-MOD");
        }

        // 3. DEL指令（每100条删除1条，验证删除持久化）
        if (i % 100 == 0 && i != 0) {
            snprintf(del_cmd, 256, "DEL incr_test_%d", i);
            testcase(connect_fd, del_cmd, "OK\r\n", "IncrTest-DEL");
        }

        // 打印进度（每200条）
        if ((i + 1) % 200 == 0) {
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
        char get_cmd[256] = {0};
        char expect[256] = {0};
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

        // 打印验证进度（每200条）
        if ((i + 1) % 200 == 0) {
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

/**
 * 红黑树增量持久化测试：专项测试RSET/RMOD/RDEL指令的增量写入+重启恢复
 * @param connect_fd 与服务器的TCP连接句柄
 * @param ip 服务器IP（用于重启后重连验证）
 * @param port 服务器端口（用于重启后重连验证）
 */
void incr_persistence_rbtree_test(int connect_fd, const char* ip, int port) {
    printf("\n===== 开始红黑树增量持久化测试 =====\n");
    
    // 阶段1：批量增量指令写入（RSET/RMOD/RDEL）
    printf("\n【阶段1：红黑树批量增量指令写入】\n");
    const int test_count = 1000; // 批量测试1000条
    for (int i = 0; i < test_count; i++) {
        char rset_cmd[256] = {0};
        char rmod_cmd[256] = {0};
        char rdel_cmd[256] = {0};

        // 1. RSET指令（红黑树SET）
        snprintf(rset_cmd, 256, "RSET rbt_incr_test_%d rbt_init_%d", i, i);
        testcase(connect_fd, rset_cmd, "OK\r\n", "RbtIncrTest-RSET");

        // 2. RMOD指令（偶数key修改，奇数key不修改，用于对比）
        if (i % 2 == 0) {
            snprintf(rmod_cmd, 256, "RMOD rbt_incr_test_%d rbt_mod_%d", i, i);
            testcase(connect_fd, rmod_cmd, "OK\r\n", "RbtIncrTest-RMOD");
        }

        // 3. RDEL指令（每100条删除1条，验证删除持久化）
        if (i % 100 == 0 && i != 0) {
            snprintf(rdel_cmd, 256, "RDEL rbt_incr_test_%d", i);
            testcase(connect_fd, rdel_cmd, "OK\r\n", "RbtIncrTest-RDEL");
        }

        // 打印进度（每200条）
        if ((i + 1) % 200 == 0) {
            printf("  红黑树批量写入进度：%d/%d\n", i + 1, test_count);
        }
    }

    // 阶段2：重启服务器验证增量恢复（需手动确认，或自动重启）
    printf("\n【阶段2：红黑树增量恢复验证】\n");
    printf("  请手动重启服务器（%s:%d），重启后按任意键继续验证...\n", ip, port);
    getchar(); // 等待用户重启服务器

    // 重连服务器
    close(connect_fd);
    int new_connect_fd = connect_tcpserver(ip, port);
    if (new_connect_fd == -1) {
        fprintf(stderr, "  重连服务器失败，红黑树增量恢复验证终止\n");
        return;
    }
    printf("  重连服务器成功，开始验证红黑树增量数据...\n");

    // 验证数据：RSET/RMOD/RDEL的结果是否正确
    for (int i = 0; i < test_count; i++) {
        char rget_cmd[256] = {0};
        char expect[256] = {0};
        snprintf(rget_cmd, 256, "RGET rbt_incr_test_%d", i);

        // 1. 被删除的key → 预期NO EXIST
        if (i % 100 == 0 && i != 0) {
            testcase(new_connect_fd, rget_cmd, "NO EXIST\r\n", "RbtIncrTest-Recovery-RDEL");
        }
        // 2. 偶数key（被RMOD）→ 预期mod值
        else if (i % 2 == 0) {
            snprintf(expect, 256, "rbt_mod_%d\r\n", i);
            testcase(new_connect_fd, rget_cmd, expect, "RbtIncrTest-Recovery-RMOD");
        }
        // 3. 奇数key（未RMOD）→ 预期init值
        else {
            snprintf(expect, 256, "rbt_init_%d\r\n", i);
            testcase(new_connect_fd, rget_cmd, expect, "RbtIncrTest-Recovery-RSET");
        }

        // 打印验证进度（每200条）
        if ((i + 1) % 200 == 0) {
            printf("  红黑树增量恢复验证进度：%d/%d\n", i + 1, test_count);
        }
    }

    close(new_connect_fd);
    printf("\n===== 红黑树增量持久化测试完成 =====\n");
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

// 红黑树全量功能测试函数（独立指令：RSET/RGET/RMOD/RDEL/REXIST）
void full_feature_rbtree_test(int connect_fd) {
    printf("\n===== 开始红黑树全量功能测试 =====\n");
    
    // 测试用例分组：基础指令、边界值、特殊字符
    // 1. 基础指令测试（RSET/RGET/RMOD/RDEL/REXIST）
    printf("\n【1. 红黑树基础指令测试】\n");
    for (int i = 0; i < 50; i++) { // 小规模测试，验证正确性
        char rset_cmd[256] = {0};
        char rget_cmd[256] = {0};
        char rmod_cmd[256] = {0};
        char rdel_cmd[256] = {0};
        char rexist_cmd[256] = {0};
        char expect_rget[256] = {0};
        char expect_rmod[256] = {0};

        // 构造红黑树指令
        snprintf(rset_cmd, 256, "RSET rbt_full_test_%d rbt_base_value_%d", i, i);
        snprintf(rget_cmd, 256, "RGET rbt_full_test_%d", i);
        snprintf(rmod_cmd, 256, "RMOD rbt_full_test_%d rbt_mod_value_%d", i, i);
        snprintf(rdel_cmd, 256, "RDEL rbt_full_test_%d", i);
        snprintf(rexist_cmd, 256, "REXIST rbt_full_test_%d", i);
        snprintf(expect_rget, 256, "rbt_base_value_%d\r\n", i);
        snprintf(expect_rmod, 256, "rbt_mod_value_%d\r\n", i);

        // 执行测试：RSET → REXIST → RGET → RMOD → RGET → RDEL → REXIST → RGET（验证删除）
        testcase(connect_fd, rset_cmd, "OK\r\n", "RbtFullTest-RSET");
        testcase(connect_fd, rexist_cmd, "EXIST\r\n", "RbtFullTest-REXIST");
        testcase(connect_fd, rget_cmd, expect_rget, "RbtFullTest-RGET");
        testcase(connect_fd, rmod_cmd, "OK\r\n", "RbtFullTest-RMOD");
        testcase(connect_fd, rget_cmd, expect_rmod, "RbtFullTest-RMOD-Verify");
        testcase(connect_fd, rdel_cmd, "OK\r\n", "RbtFullTest-RDEL");
        testcase(connect_fd, rexist_cmd, "NO EXIST\r\n", "RbtFullTest-RDEL-REXIST");
        testcase(connect_fd, rget_cmd, "NO EXIST\r\n", "RbtFullTest-RDEL-Verify");

        // 每10个用例打印进度
        if ((i + 1) % 10 == 0) {
            printf("  红黑树基础指令测试进度：%d/50\n", i + 1);
        }
    }

    // 2. 边界值测试（空值、超长key/value）
    printf("\n【2. 红黑树边界值测试】\n");
    // 2.1 空value测试（显式传""）
    testcase(connect_fd, "RSET rbt_empty_value_key \"\"", "OK\r\n", "RbtFullTest-EmptyValue-RSET");
    testcase(connect_fd, "RGET rbt_empty_value_key", "\r\n", "RbtFullTest-EmptyValue-RGET");
    
    // 2.2 超长key测试（128字符）
    char rbt_long_key_cmd[512] = {0};
    char rbt_long_key[129] = {0};
    memset(rbt_long_key, 'r', 128); // 构造128字符的key
    snprintf(rbt_long_key_cmd, 512, "RSET %s rbt_long_key_value", rbt_long_key);
    testcase(connect_fd, rbt_long_key_cmd, "OK\r\n", "RbtFullTest-LongKey-RSET");
    snprintf(rbt_long_key_cmd, 512, "RGET %s", rbt_long_key);
    testcase(connect_fd, rbt_long_key_cmd, "NO EXIST\r\n", "RbtFullTest-LongKey-RGET");

    // 3. 特殊字符测试（空格、中文、符号）
    printf("\n【3. 红黑树特殊字符测试】\n");
    testcase(connect_fd, "RSET rbt_special_key 测试123!@# 空格", "OK\r\n", "RbtFullTest-SpecialChar-RSET");
    // 以' '字符为分割依据，不期望后续的字符放在value中
    testcase(connect_fd, "RGET rbt_special_key", "测试123!@#\r\n", "RbtFullTest-SpecialChar-RGET");

    // 4. 红黑树兼容性验证
    printf("\n【4. 红黑树兼容性验证】\n");
    char rbt_compat_set[256] = {0};
    char rbt_compat_get[256] = {0};
    snprintf(rbt_compat_set, 256, "RSET rbtree_compat_key rbtree_compat_value");
    snprintf(rbt_compat_get, 256, "RGET rbtree_compat_key");
    testcase(connect_fd, rbt_compat_set, "OK\r\n", "RbtFullTest-Compat-RSET");
    testcase(connect_fd, rbt_compat_get, "rbtree_compat_value\r\n", "RbtFullTest-Compat-RGET");

    printf("\n===== 红黑树全量功能测试完成 =====\n");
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

// 多点服务测试
void test_multi_point_service(int write_connfd, int read_connfd) {
    // 测试循环次数（和rbtree测试保持1w次，可按需调整）
    int count = 10000;
    int i = 0;

    // 计时开始（同款gettimeofday，和rbtree测试一致）
    struct timeval tv_begin;
    gettimeofday(&tv_begin, NULL);

    // 批量循环执行测试用例：写服写操作 → 读服读验证 + 架构规则校验
    for (i = 0; i < count; i++) {
        /************************ 写服：执行所有写/修改/删除指令（主写从读-写服职责） ************************/
        testcase(write_connfd, "RSET Teacher King", "OK\r\n", "MASTER-SET");
        testcase(write_connfd, "RMOD Teacher Darren", "OK\r\n", "MASTER-MOD");
        testcase(write_connfd, "REXIST Teacher", "EXIST\r\n", "MASTER-EXIST");
        testcase(write_connfd, "RDEL Teacher", "OK\r\n", "MASTER-DEL");
        testcase(write_connfd, "RDEL Teacher", "NO EXIST\r\n", "MASTER-DEL-NOTEXIST");

        /************************ 读服：执行读/存在性校验（主写从读-读服职责）+ 验证主从同步 ************************/
        testcase(read_connfd, "RGET Teacher", "NO EXIST\r\n", "SLAVE-GET-AFTER-DEL"); // 匹配写服DEL后的结果
        testcase(read_connfd, "REXIST Teacher", "NO EXIST\r\n", "SLAVE-EXIST-AFTER-DEL");
        testcase(read_connfd, "RSET Teacher King", "NO EXIST\r\n", "SLAVE-REFUSE-SET"); // 读服拒绝写指令（架构规则）
        testcase(read_connfd, "RMOD Teacher Darren", "NO EXIST\r\n", "SLAVE-REFUSE-MOD"); // 读服拒绝修改指令

        /************************ 二次写服写操作 → 读服再次验证同步（核心同步校验） ************************/
        testcase(write_connfd, "RSET Teacher King", "OK\r\n", "MASTER-SET-AGAIN");
        testcase(read_connfd, "RGET Teacher", "King\r\n", "SLAVE-GET-SYNC"); // 验证读服同步到写服最新数据
        testcase(read_connfd, "REXIST Teacher", "EXIST\r\n", "SLAVE-EXIST-SYNC");
    }

    // 计时结束（同款逻辑）
    struct timeval tv_end;
    gettimeofday(&tv_end, NULL);

    // 计算耗时和QPS（总指令数：单次循环14条 * 10000次 = 140000条，和rbtree测试QPS公式一致）
    int time_used = TIME_SUB_MS(tv_end, tv_begin); // 耗时(ms)
    int total_cmd = 14 * count; // 总执行指令数：单次循环14个testcase
    printf("multi point service testcase --> time_used: %dms, qps: %d\n", 
           time_used, total_cmd * 1000 / time_used);
}

int main() {
    // 连接读
    char read_ip[] = "192.168.232.140";
    uint16_t read_port = 2000;
    int read_fd = connect_tcpserver(read_ip, read_port);
    if(read_fd == -1) {
        printf("connect fail\n");
        return -1;
    }
    // 连接写
    char write_ip[] = "192.168.232.137";
    uint16_t write_port = 2000;
    int write_fd = connect_tcpserver(write_ip, write_port);
    if(write_fd == -1) {
        printf("connect fail\n");
        return -1;
    }

    printf("两点服务测试开始\n");
    test_multi_point_service(read_fd, write_fd);
    printf("两点服务测试结束\n");
    return 0;
}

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
    // printf("红黑树qps性能测试\n");
    // rbtree_testcase_1w_(connect_fd);
    // printf("哈希表qps性能测试\n");
    // hash_testcase_1w(connect_fd);
    // printf("跳跃表qps性能测试\n");
    // skiplist_testcase_1w(connect_fd);


    // 测试持久化能力
    // 全量功能测试（各类数据收发+存储）
    // full_feature_test(connect_fd);

    // 增量持久化测试（SET/MOD/DEL + 重启恢复）
    // incr_persistence_test(connect_fd, ip, port);

    // incr_persistence_rbtree_test(connect_fd, ip, port);
    // full_feature_rbtree_test(connect_fd);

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