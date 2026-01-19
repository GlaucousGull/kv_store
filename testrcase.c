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

int send_msg(int connect_fd, char* msg, int length) {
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

void testcase(int connect_fd, char* msg, char* pattern, char* description) {
	if (!msg || !pattern || !description) return ;

	send_msg(connect_fd, msg, strlen(msg));

	char result[MAX_MSG_LENGTH] = {0};
	recv_msg(connect_fd, result, MAX_MSG_LENGTH);

	if (strcmp(result, pattern) == 0) {
		printf("==> PASS ->  %s\n", description);
	} else {
		printf("==> FAILED -> %s, '%s' != '%s' \n", description, result, pattern);
		return;
	}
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

	int count = 1000;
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

void test_persistence(int connect_fd) {
    for(int i = 0; i < 1000; i++) {
        char cmd[128] = {0};
        snprintf(cmd, 128, "SET people%d chen%d", i, i);
        testcase(connect_fd, cmd, "OK\r\n", "REST-People");
    }
}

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
    // array_testcase_1w(connect_fd);
    // rbtree_testcase_1w_(connect_fd);
    // hash_testcase_1w(connect_fd);
    // skiplist_testcase_1w(connect_fd);


    // 测试持久化能力
    test_persistence(connect_fd);

    printf("\n===== 所有测试用例执行完成 =====\n");
}