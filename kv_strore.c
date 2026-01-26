


#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define _XOPEN_SOURCE
#include "kv_strore.h"
#include "kvs_persistence_c.h"
#include "kvs_alloc.h"
#include <pthread.h>
#include <signal.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <fcntl.h>
#include <wait.h>

const char* g_full_filename =  "./kvFullTest.txt";
const char* g_incr_filename =  "./kvIncrTest.txt";

// 全局实例由各模块单独定义：
// - `kvs_array.c` 定义 `global_array`
// - `kvs_rbtree.c` 定义 `global_rbtree`

#if ENABLE_FULL_PERSISTENCE
// 全局持久化句柄
KVPersistenceHandle g_kv_persist_handle;
#endif

#if ENABLE_INCR_PERSISTENCE
// 全局指令持久化句柄
KVPersistenceHandle g_kv_incr_persist_handle;
#endif


// 内存缓冲设计
#define KV_BUFFER_THRESHOLD 10000     // 缓冲阈值
int g_kv_opreator_count = 0;                      // 缓冲操作计数器
pthread_mutex_t g_kv_mutex;         // 计数器锁

#if ENABLE_FULL_PERSISTENCE
// 信号处理函数
static void sigchld_handler(int sig) {
    // 屏蔽未使用参数的警告
    (void)sig;
    // 循环+WNOHANG：批量回收所有已退出的子进程，不阻塞
    pid_t pid;
    // waitpid返回值>0表示回收了一个子进程，=0表示无已退出子进程，=-1表示无更多子进程
    while ((pid = waitpid(-1, NULL, WNOHANG)) > 0) {
        // 可选：打印回收日志（注意：信号处理函数中printf不是100%异步安全，建议仅调试用）
        // fprintf(stderr, "回收刷盘子进程，PID=%d\n", pid);
    }
}

//
void kv_flush_sigchld_init() {
    struct sigaction sa;
    // 清空信号屏蔽集
    sigemptyset(&sa.sa_mask);
    sa.sa_handler = sigchld_handler;
    // 保持原有flags（适配网络协程，避免系统调用中断）
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    // 注册SIGCHLD信号
    if (sigaction(SIGCHLD, &sa, NULL) == -1) {
        perror("sigaction注册失败");
    }
}

int kv_persist_flush() {
    // printf("输出落盘\n");
    int ret = -1;
    // 检查持久化句柄是否有效
    if (!g_kv_persist_handle) {
        printf("刷盘失败：持久化句柄为空\n");
        return -1;
    }

    if (pthread_mutex_lock(&g_kv_mutex) != 0) {
        perror("pthread_mutex_lock failed");
        return -1;
    }
    pid_t pid = fork();
    // 重新打开文件并清空文件内容
    if(pid == 0) {
        kv_persistence_open_write(g_kv_persist_handle);
        #if ENABLE_ARRAY
        ret = kv_persistence_save_from_container(g_kv_persist_handle, &global_array);
        #elif ENABLE_RBTREE
        ret = kv_persistence_save_from_container(g_kv_persist_handle, &global_rbtree);
        #elif ENABLE_HASH
        ret = kv_persistence_save_from_container(g_kv_persist_handle, &global_hash);
        #elif ENABLE_SKIPLIST
        ret = kv_persistence_save_from_container(g_kv_persist_handle, &global_skiplist);
        #endif
        if(ret == 0) {
            _exit(0);
        }else {
            _exit(1);
        }
    } else if (pid < 0) {
        perror("fork fail");
        pthread_mutex_unlock(&g_kv_mutex);
        return -1;
    }

    /* parent process: 已成功 fork 子进程，重置计数并释放锁 */
    if (pid > 0) {
        g_kv_opreator_count = 0;
        pthread_mutex_unlock(&g_kv_mutex);
        ret = 0; // 父进程将返回成功（实际写入由子进程完成）
    }

    // 打印刷盘结果
    // if (ret == 0) {
    //     printf("刷盘成功：操作计数重置为0\n");
    //     g_kv_opreator_count = 0;
    // } else {
    //     printf("刷盘失败：持久化接口返回错误码=%d\n", ret);
    // }

    return ret;
}
#endif

#if ENABLE_FULL_PERSISTENCE
// 信号处理函数
void signal_int_hander(int sig) {
    if(sig != SIGINT) return;

    printf("退出信号传递，正在引导程序退出\n");
    kv_persist_flush();
    dest_kvengine();
    fflush(stdout);
    exit(0);
}
#endif

#if ENABLE_INCR_PERSISTENCE
// 信号处理函数
void signal_int_hander_incr(int sig) {
    if(sig != SIGINT) return;

    printf("退出信号传递，正在引导程序退出\n");
    dest_kvengine();
    exit(0);
}
#endif

// 内存分配/释放由 kvs_alloc.c 提供，避免在多个翻译单元中重复定义符号。
// 如果需要在头文件中声明，请在合适的头文件中添加：
//   void *kvs_malloc(size_t size);
//   void kvs_free(void *ptr);

const char *command[] = {
    #if ENABLE_ARRAY
	"SET", "GET", "DEL", "MOD", "EXIST",
    #endif
    #if ENABLE_RBTREE
	"RSET", "RGET", "RDEL", "RMOD", "REXIST",
    #endif
    #if ENABLE_HASH
	"HSET", "HGET", "HDEL", "HMOD", "HEXIST",
    #endif
    #if ENABLE_SKIPLIST
    "SSET", "SGET", "SDEL", "SMOD", "SEXIST"
    #endif
};

enum {
	KVS_CMD_START = 0,
	// array
    #if ENABLE_ARRAY
	KVS_CMD_SET = KVS_CMD_START,
	KVS_CMD_GET,
	KVS_CMD_DEL,
	KVS_CMD_MOD,
	KVS_CMD_EXIST,
    #endif

	// rbtree
    #if ENABLE_RBTREE
	KVS_CMD_RSET = KVS_CMD_START,
	KVS_CMD_RGET,
	KVS_CMD_RDEL,
	KVS_CMD_RMOD,
	KVS_CMD_REXIST,
    #endif

	// hash
    #if ENABLE_HASH
	KVS_CMD_HSET = KVS_CMD_START,
	KVS_CMD_HGET,
	KVS_CMD_HDEL,
	KVS_CMD_HMOD,
	KVS_CMD_HEXIST,
    #endif

	// skiplist
    #if ENABLE_SKIPLIST
	KVS_CMD_SSET = KVS_CMD_START,
	KVS_CMD_SGET,
	KVS_CMD_SDEL,
	KVS_CMD_SMOD,
	KVS_CMD_SEXIST,
    #endif
	
	KVS_CMD_COUNT,
};



const char *response[] = {

};


// 最终正确的kvs_split_token（复制替换你的版本）
int kvs_split_token(char *msg, char *tokens[]) {
    if (msg == NULL || tokens == NULL) return -1;

    // 先清空msg里的换行符（避免分割结果带\r\n）→ 新增！
    msg[strcspn(msg, "\r\n")] = '\0';

    int idx = 0;
    char *token = strtok(msg, " ");
    
    while (token != NULL) {
        if (idx >= KVS_MAX_TOKENS - 1) break;
        tokens[idx ++] = token;
        token = strtok(NULL, " ");
    }

    return idx == 0 ? -1 : idx; // 无token返回-1，而非0
}

// // SET Key Value
// // tokens[0] : SET
// // tokens[1] : Key
// // tokens[2] : Value

int kvs_filter_protocol(char **tokens, int count, char *response) {
    // 初始化响应长度（避免未赋值）
    int length = 0;
    // 1. 基础检查（修改：失败时返回响应长度，而非-1）
    if (tokens[0] == NULL || count == 0 || response == NULL) {
        printf("kvs_filter_protocol error\n");
        length = sprintf(response, "ERROR\r\n");
        return length; // 统一返回长度，不是-1
    }

    // 2. 打印cmd
    // printf("匹配cmd：tokens[0]=%s\n", tokens[0]);

    // 3. 匹配cmd
    int cmd = KVS_CMD_START;
    int cmd_found = 0; // 标记是否匹配到cmd
    for (cmd = KVS_CMD_START; cmd < KVS_CMD_COUNT; cmd++) {
        if(command[cmd] == NULL) {
            printf("cmdmand[cmd] == NULL cmd = %d\n", cmd);
        }
        if (strcmp(tokens[0], command[cmd]) == 0) {
            cmd_found = 1;
            break;
        }
    }
    // 匹配失败处理（修改：返回长度，而非-1）
    if (!cmd_found) {
        // printf("未匹配到cmd：%s\n", tokens[0]);
        length = sprintf(response, "UNKNOWN CMD\r\n");
        return length; // 统一返回长度
    }
    // printf("匹配到cmd：%d（%s）\n", cmd, command[cmd]);

    int ret = 0;
    char *key = NULL;
    char *value = NULL;

    // 4. 按指令类型检查参数数量+空指针（核心防越界！）
    switch(cmd) {
#if ENABLE_ARRAY
		case KVS_CMD_SET: {
			// SET需要3个参数（count>=3）+ 空指针检查
			if (count < 3 || tokens[1] == NULL || tokens[2] == NULL) {
				length = sprintf(response, "PARAM ERROR: SET需要Key和Value\r\n");
				break;
			}
			key = tokens[1];
			value = tokens[2];
			// printf("执行SET：key=%s, value=%s\n", key, value); // 调试打印
			ret = kvs_array_set(&global_array ,key, value);
			// 适配底层返回值：正确的映射关系！
			if (ret < 0) { // 参数错误/内存失败/数组满
				length = sprintf(response, "ERROR\r\n");
			} else if (ret == 0) { // key不存在，SET成功
				length = sprintf(response, "OK\r\n");
			} else { // ret==1，key已存在
				length = sprintf(response, "EXIST\r\n");
			}
            // ========== 新增：增量持久化条件编译 ==========
            #if ENABLE_INCR_PERSISTENCE
            // 仅开启增量模式时，才记录指令到增量文件
            // printf("文件写入增量指令 cmd = %s, key = %s, vlaue = %s\n", tokens[0], tokens[1], tokens[2]);
            // printf("对象地址为：%p\n", g_kv_incr_persist_handle);
            kv_incr_persistrence_app(g_kv_incr_persist_handle, tokens[0], tokens[1], tokens[2]);
            #endif
			break;
		}

        case KVS_CMD_GET: {
            // GET需要2个参数 + 空指针检查
            if (count < 2 || tokens[1] == NULL) {
                length = sprintf(response, "PARAM ERROR: GET需要Key\r\n");
                break;
            }
            key = tokens[1];
            char *result = kvs_array_get(&global_array, key);
            if (result == NULL) {
                length = sprintf(response, "NO EXIST\r\n");
            } else {
                length = sprintf(response, "%s\r\n", result);
            }
            // GET指令无需记录增量（查询类指令）
            break;
		}

        case KVS_CMD_DEL: {
            // DEL需要2个参数 + 空指针检查
            if (count < 2 || tokens[1] == NULL) {
                length = sprintf(response, "PARAM ERROR: DEL需要Key\r\n");
                break;
            }
            key = tokens[1];
            ret = kvs_array_del(&global_array ,key);
            // 适配底层返回值：ret<0=错误，ret=0=成功删除，ret>0=不存在
            if (ret < 0) {
                length = sprintf(response, "ERROR\r\n");
            } else if (ret == 0) {
                length = sprintf(response, "OK\r\n");
            } else {
                length = sprintf(response, "NO EXIST\r\n");
            }
            // ========== 新增：增量持久化条件编译 + 修复参数错误 ==========
            #if ENABLE_INCR_PERSISTENCE
            // DEL指令只有key，value传NULL（原代码传tokens[2]会越界）
            kv_incr_persistrence_app(g_kv_incr_persist_handle, tokens[0], tokens[1], "");
            #endif
            break;
		}

        case KVS_CMD_MOD: {
            // MOD需要3个参数 + 空指针检查
            if (count < 3 || tokens[1] == NULL || tokens[2] == NULL) {
                length = sprintf(response, "PARAM ERROR: MOD需要Key和Value\r\n");
                break;
            }
            key = tokens[1];
            value = tokens[2];
            ret = kvs_array_mod(&global_array ,key, value);
            if (ret < 0) {
                length = sprintf(response, "ERROR\r\n");
            } else if (ret == 0) {
                length = sprintf(response, "OK\r\n");
            } else {
                length = sprintf(response, "NO EXIST\r\n");
            }
            // ========== 新增：增量持久化条件编译 ==========
            #if ENABLE_INCR_PERSISTENCE
            kv_incr_persistrence_app(g_kv_incr_persist_handle, tokens[0], tokens[1], tokens[2]);
            #endif
            break;
		}

        case KVS_CMD_EXIST: {
            // EXIST需要2个参数 + 空指针检查
            if (count < 2 || tokens[1] == NULL) {
                length = sprintf(response, "PARAM ERROR: EXIST需要Key\r\n");
                break;
            }
            key = tokens[1];
            ret = kvs_array_exist(&global_array ,key);
            if (ret == 0) {
                length = sprintf(response, "EXIST\r\n");
            } else {
                length = sprintf(response, "NO EXIST\r\n");
            }
            // EXIST指令无需记录增量（查询类指令）
            break;
		}
#endif

#if ENABLE_RBTREE
    // ========== RSET：红黑树SET操作 ==========
    case KVS_CMD_RSET: {
        // SET需要3个参数（count>=3）+ 空指针检查
        if (count < 3 || tokens[1] == NULL || tokens[2] == NULL) {
            length = sprintf(response, "PARAM ERROR: SET需要Key和Value\r\n");
            break;
        }
        key = tokens[1];
        value = tokens[2];
        ret = kvs_rbtree_set(&global_rbtree ,key, value);
        
        // 匹配返回值：分3种情况
        if (ret < 0) {
            // 细分：-1=key已存在，其他负数=严重错误
            if (ret == -1) {
                length = sprintf(response, "EXIST\r\n"); // key已存在
            } else {
                length = sprintf(response, "ERROR\r\n"); // 内存失败等错误
            }
        } else if (ret == 0) {
            length = sprintf(response, "OK\r\n"); // 插入成功
        }
        // ========== 新增：增量持久化条件编译 ==========
        #if ENABLE_INCR_PERSISTENCE
        kv_incr_persistrence_app(g_kv_incr_persist_handle, tokens[0], tokens[1], tokens[2]);
        #endif
        break;
	}

    // ========== RGET：红黑树GET操作 ==========
    case KVS_CMD_RGET: {
        // GET需要2个参数 + 空指针检查
        if (count < 2 || tokens[1] == NULL) {
            length = sprintf(response, "PARAM ERROR: GET需要Key\r\n");
            break;
        }
        key = tokens[1];
        char *result = kvs_rbtree_get(&global_rbtree, key);
        
        // 匹配返回值：找到/未找到
        if (result == NULL) {
            length = sprintf(response, "NO EXIST\r\n"); // key不存在
        } else {
            length = sprintf(response, "%s\r\n", result); // 返回value
        }
        // GET指令无需记录增量
        break;
	}

    // ========== RDEL：红黑树DEL操作 ==========
    case KVS_CMD_RDEL: {
        // DEL需要2个参数 + 空指针检查
        if (count < 2 || tokens[1] == NULL) {
            length = sprintf(response, "PARAM ERROR: DEL需要Key\r\n");
            break;
        }
        key = tokens[1];
        ret = kvs_rbtree_del(&global_rbtree ,key);
        
        // 匹配返回值：成功/不存在/错误
        if (ret < 0) {
            if (ret == -1) {
                length = sprintf(response, "NO EXIST\r\n"); // key不存在
            } else {
                length = sprintf(response, "ERROR\r\n"); // 严重错误
            }
        } else if (ret == 0) {
            length = sprintf(response, "OK\r\n"); // 删除成功
        }
        // ========== 新增：增量持久化条件编译 + 修复参数错误 ==========
        #if ENABLE_INCR_PERSISTENCE
        kv_incr_persistrence_app(g_kv_incr_persist_handle, tokens[0], tokens[1], "");
        #endif
        break;
	}

    // ========== RMOD：红黑树MOD操作 ==========
    case KVS_CMD_RMOD: {
        // MOD需要3个参数 + 空指针检查
        if (count < 3 || tokens[1] == NULL || tokens[2] == NULL) {
            length = sprintf(response, "PARAM ERROR: MOD需要Key和Value\r\n");
            break;
        }
        key = tokens[1];
        value = tokens[2];
        ret = kvs_rbtree_mod(&global_rbtree ,key, value);
        
        // 匹配返回值：成功/不存在/错误
        if (ret < 0) {
            if (ret == -1) {
                length = sprintf(response, "NO EXIST\r\n"); // key不存在
            } else {
                length = sprintf(response, "ERROR\r\n"); // 严重错误
            }
        } else if (ret == 0) {
            length = sprintf(response, "OK\r\n"); // 修改成功
        }
        // ========== 新增：增量持久化条件编译 ==========
        #if ENABLE_INCR_PERSISTENCE
        kv_incr_persistrence_app(g_kv_incr_persist_handle, tokens[0], tokens[1], tokens[2]);
        #endif
        break;
	}

    // ========== REXIST：红黑树EXIST操作 ==========
    case KVS_CMD_REXIST: {
        // EXIST需要2个参数 + 空指针检查
        if (count < 2 || tokens[1] == NULL) {
            length = sprintf(response, "PARAM ERROR: EXIST需要Key\r\n");
            break;
        }
        key = tokens[1];
        ret = kvs_rbtree_exist(&global_rbtree ,key);
        
        // 匹配返回值：存在/不存在
        if (ret == 0) {
            length = sprintf(response, "EXIST\r\n"); // key存在
        } else {
            length = sprintf(response, "NO EXIST\r\n"); // key不存在/参数错
        }
        // EXIST指令无需记录增量
        break;
	}
#endif

#if ENABLE_HASH
    // ========== HSET：哈希表SET操作 ==========
    case KVS_CMD_HSET: {
        // SET需要3个参数（count>=3）+ 空指针检查
        if (count < 3 || tokens[1] == NULL || tokens[2] == NULL) {
            length = sprintf(response, "PARAM ERROR: SET需要Key和Value\r\n");
            break;
        }
        key = tokens[1];
        value = tokens[2];
        ret = kvs_hash_set(&global_hash ,key, value);
        
        // 匹配返回值：分3种情况
        if (ret < 0) {
            // 细分：-1=key已存在，其他负数=严重错误
            if (ret == -1) {
                length = sprintf(response, "EXIST\r\n"); // key已存在
            } else {
                length = sprintf(response, "ERROR\r\n"); // 内存失败等错误
            }
        } else if (ret == 0) {
            length = sprintf(response, "OK\r\n"); // 插入成功
        }
        // ========== 新增：增量持久化条件编译 ==========
        #if ENABLE_INCR_PERSISTENCE
        kv_incr_persistrence_app(g_kv_incr_persist_handle, tokens[0], tokens[1], tokens[2]);
        #endif
        break;
	}

    // ========== HGET：哈希表GET操作 ==========
    case KVS_CMD_HGET: {
        // GET需要2个参数 + 空指针检查
        if (count < 2 || tokens[1] == NULL) {
            length = sprintf(response, "PARAM ERROR: GET需要Key\r\n");
            break;
        }
        key = tokens[1];
        char *result = kvs_hash_get(&global_hash, key);
        
        // 匹配返回值：找到/未找到
        if (result == NULL) {
            length = sprintf(response, "NO EXIST\r\n"); // key不存在
        } else {
            length = sprintf(response, "%s\r\n", result); // 返回value
        }
        // GET指令无需记录增量
        break;
	}

    // ========== HDEL：哈希表DEL操作 ==========
    case KVS_CMD_HDEL: {
        // DEL需要2个参数 + 空指针检查
        if (count < 2 || tokens[1] == NULL) {
            length = sprintf(response, "PARAM ERROR: DEL需要Key\r\n");
            break;
        }
        key = tokens[1];
        ret = kvs_hash_del(&global_hash ,key);
        
        // 匹配返回值：成功/不存在/错误
        if (ret < 0) {
            if (ret == -1) {
                length = sprintf(response, "NO EXIST\r\n"); // key不存在
            } else {
                length = sprintf(response, "ERROR\r\n"); // 严重错误
            }
        } else if (ret == 0) {
            length = sprintf(response, "OK\r\n"); // 删除成功
        }
        // ========== 新增：增量持久化条件编译 + 修复参数错误 ==========
        #if ENABLE_INCR_PERSISTENCE
        kv_incr_persistrence_app(g_kv_incr_persist_handle, tokens[0], tokens[1], "");
        #endif
        break;
	}

    // ========== HMOD：哈希表MOD操作 ==========
    case KVS_CMD_HMOD: {
        // MOD需要3个参数 + 空指针检查
        if (count < 3 || tokens[1] == NULL || tokens[2] == NULL) {
            length = sprintf(response, "PARAM ERROR: MOD需要Key和Value\r\n");
            break;
        }
        key = tokens[1];
        value = tokens[2];
        ret = kvs_hash_mod(&global_hash ,key, value);
        
        // 匹配返回值：成功/不存在/错误
        if (ret < 0) {
            if (ret == -1) {
                length = sprintf(response, "NO EXIST\r\n"); // key不存在
            } else {
                length = sprintf(response, "ERROR\r\n"); // 严重错误
            }
        } else if (ret == 0) {
            length = sprintf(response, "OK\r\n"); // 修改成功
        }
        // ========== 新增：增量持久化条件编译 ==========
        #if ENABLE_INCR_PERSISTENCE
        kv_incr_persistrence_app(g_kv_incr_persist_handle, tokens[0], tokens[1], tokens[2]);
        #endif
        break;
	}

    // ========== HEXIST：哈希表EXIST操作 ==========
    case KVS_CMD_HEXIST: {
        // EXIST需要2个参数 + 空指针检查
        if (count < 2 || tokens[1] == NULL) {
            length = sprintf(response, "PARAM ERROR: EXIST需要Key\r\n");
            break;
        }
        key = tokens[1];
        ret = kvs_hash_exist(&global_hash ,key);
        
        // 匹配返回值：存在/不存在
        if (ret == 0) {
            length = sprintf(response, "EXIST\r\n"); // key存在
        } else {
            length = sprintf(response, "NO EXIST\r\n"); // key不存在/参数错
        }
        // EXIST指令无需记录增量
        break;
	}
#endif

#if ENABLE_SKIPLIST
    // ========== SSET：跳跃表SET操作 ==========
    case KVS_CMD_SSET: {
        // SET需要3个参数（count>=3）+ 空指针检查
        if (count < 3 || tokens[1] == NULL || tokens[2] == NULL) {
            length = sprintf(response, "PARAM ERROR: SET需要Key和Value\r\n");
            break;
        }
        key = tokens[1];
        value = tokens[2];
        ret = kvs_skiplist_set(&global_skiplist ,key, value);
        
        // 匹配返回值：分3种情况
        if (ret < 0) {
            // 细分：-1=key已存在，其他负数=严重错误
            if (ret == -1) {
                length = sprintf(response, "EXIST\r\n"); // key已存在
            } else {
                length = sprintf(response, "ERROR\r\n"); // 内存失败等错误
            }
        } else if (ret == 0) {
            length = sprintf(response, "OK\r\n"); // 插入成功
        }
        // ========== 新增：增量持久化条件编译 ==========
        #if ENABLE_INCR_PERSISTENCE
        kv_incr_persistrence_app(g_kv_incr_persist_handle, tokens[0], tokens[1], tokens[2]);
        #endif
        break;
	}

    // ========== SGET：跳跃表GET操作 ==========
    case KVS_CMD_SGET: {
        // GET需要2个参数 + 空指针检查
        if (count < 2 || tokens[1] == NULL) {
            length = sprintf(response, "PARAM ERROR: GET需要Key\r\n");
            break;
        }
        key = tokens[1];
        char *result = kvs_skiplist_get(&global_skiplist, key);
        
        // 匹配返回值：找到/未找到
        if (result == NULL) {
            length = sprintf(response, "NO EXIST\r\n"); // key不存在
        } else {
            length = sprintf(response, "%s\r\n", result); // 返回value
        }
        // GET指令无需记录增量
        break;
	}

    // ========== SDEL：跳跃表DEL操作 ==========
    case KVS_CMD_SDEL: {
        // DEL需要2个参数 + 空指针检查
        if (count < 2 || tokens[1] == NULL) {
            length = sprintf(response, "PARAM ERROR: DEL需要Key\r\n");
            break;
        }
        key = tokens[1];
        ret = kvs_skiplist_del(&global_skiplist ,key);
        
        // 匹配返回值：成功/不存在/错误
        if (ret < 0) {
            if (ret == -1) {
                length = sprintf(response, "NO EXIST\r\n"); // key不存在
            } else {
                length = sprintf(response, "ERROR\r\n"); // 严重错误
            }
        } else if (ret == 0) {
            length = sprintf(response, "OK\r\n"); // 删除成功
        }
        // ========== 新增：增量持久化条件编译 + 修复参数错误 ==========
        #if ENABLE_INCR_PERSISTENCE
        kv_incr_persistrence_app(g_kv_incr_persist_handle, tokens[0], tokens[1], "");
        #endif
        break;
	}

    // ========== SMOD：跳跃表MOD操作 ==========
    case KVS_CMD_SMOD: {
        // MOD需要3个参数 + 空指针检查
        if (count < 3 || tokens[1] == NULL || tokens[2] == NULL) {
            length = sprintf(response, "PARAM ERROR: MOD需要Key和Value\r\n");
            break;
        }
        key = tokens[1];
        value = tokens[2];
        ret = kvs_skiplist_mod(&global_skiplist ,key, value);
        
        // 匹配返回值：成功/不存在/错误
        if (ret < 0) {
            if (ret == -1) {
                length = sprintf(response, "NO EXIST\r\n"); // key不存在
            } else {
                length = sprintf(response, "ERROR\r\n"); // 严重错误
            }
        } else if (ret == 0) {
            length = sprintf(response, "OK\r\n"); // 修改成功
        }
        // ========== 新增：增量持久化条件编译 ==========
        #if ENABLE_INCR_PERSISTENCE
        kv_incr_persistrence_app(g_kv_incr_persist_handle, tokens[0], tokens[1], tokens[2]);
        #endif
        break;
	}

    // ========== SEXIST：跳跃表EXIST操作 ==========
    case KVS_CMD_SEXIST: {
        // EXIST需要2个参数 + 空指针检查
        if (count < 2 || tokens[1] == NULL) {
            length = sprintf(response, "PARAM ERROR: EXIST需要Key\r\n");
            break;
        }
        key = tokens[1];
        ret = kvs_skiplist_exist(&global_skiplist ,key);
        
        // 匹配返回值：存在/不存在
        if (ret == 0) {
            length = sprintf(response, "EXIST\r\n"); // key存在
        } else {
            length = sprintf(response, "NO EXIST\r\n"); // key不存在/参数错
        }
        // EXIST指令无需记录增量
        break;
	}
#endif

        // 5. 处理未匹配的cmd（确保length赋值）
        default:
            length = sprintf(response, "UNSUPPORT CMD\r\n");
            break;
    }

    // 6. 确保response有值（兜底）
    if (length == 0) {
        length = sprintf(response, "UNKNOWN ERROR\r\n");
    }
    // printf("响应：%s", response); // 调试打印响应
    return length; // 所有场景统一返回响应长度
}


// /*
//  * msg: request message
//  * length: length of request message
//  * response: need to send
//  * @return : length of response
//  */

int kvs_protocol(char *msg, int length, char *response) {
    if (msg == NULL || length <= 0 || response == NULL) return -1;

    memset(response, 0, 1024);
    char *tokens[KVS_MAX_TOKENS] = {0};
    int count = kvs_split_token(msg, tokens);
    if (count == -1) {
        sprintf(response, "INVALID CMD\r\n");
        return strlen(response);
    }

    int ret = kvs_filter_protocol(tokens, count, response);
    
    #if ENABLE_FULL_PERSISTENCE
    // 计数逻辑：只要协议处理成功（ret>0），就计数
    if(ret > 0) { 
        pthread_mutex_lock(&g_kv_mutex); // 加锁保护计数（避免多线程竞争）
        int current_count = ++g_kv_opreator_count;
        pthread_mutex_unlock(&g_kv_mutex);
        
        // 新增日志：打印当前计数，便于调试
        // printf("当前操作计数：%d (阈值：%d)\n", current_count, KV_BUFFER_THRESHOLD);
        
        if(current_count >= KV_BUFFER_THRESHOLD) {
            int flush_ret = kv_persist_flush();
            if (flush_ret != 0) {
                printf("刷盘触发失败！错误码=%d\n", flush_ret);
            }
        }
    }
    #endif
    return ret;
}


int init_kvengine(void) {
    printf("引擎启动\n");
    pthread_mutex_init(&g_kv_mutex, NULL);


#if ENABLE_ARRAY
	memset(&global_array, 0, sizeof(kvs_array_t));
	kvs_array_create(&global_array);
#endif
#if ENABLE_RBTREE
	kvs_rbtree_create(&global_rbtree);
#endif
#if ENABLE_HASH
	kvs_hash_create(&global_hash);
#endif
#if ENABLE_SKIPLIST
	kvs_skiplist_create(&global_skiplist);
#endif
	return 0;
}

void dest_kvengine(void) {
#if ENABLE_ARRAY
	kvs_array_destory(&global_array);
#endif
#if ENABLE_RBTREE
    kvs_rbtree_destory(&global_rbtree);
#endif
#if ENABLE_HASH
    kvs_hash_destory(&global_hash);
#endif
#if ENABLE_SKIPLIST
    kvs_skiplist_destory(&global_skiplist);
#endif
    pthread_mutex_destroy(&g_kv_mutex);
}

#if ENABLE_FULL_PERSISTENCE
int kv_persist_init(const char* full_filename) {
    if(g_kv_persist_handle) {
        fprintf(stderr, "全量持久化句柄已初始化\n");
        return -1;
    }
    g_kv_persist_handle = kv_persistence_create(full_filename);
    if(!g_kv_persist_handle) {
        fprintf(stderr, "全量持久化句柄创建失败\n");
        return -1;
    }

    // 默认打开读文件流
    if(kv_persistence_open_read(g_kv_persist_handle)) {
        fprintf(stderr, "警告，初始化打开读文件流失败\n");
    }

    // 从文件中读取数据，同步到已启用的容器中
#if ENABLE_ARRAY
    if(kv_persistence_load_to_container(g_kv_persist_handle, &global_array)) {
        fprintf(stderr, "从文件中加载数据到容器失败\n");
    }
#elif ENABLE_RBTREE
    if(kv_persistence_load_to_container(g_kv_persist_handle, &global_rbtree)) {
        fprintf(stderr, "从文件中加载数据到容器失败\n");
    }
#elif ENABLE_HASH
    if(kv_persistence_load_to_container(g_kv_persist_handle, &global_hash)) {
        fprintf(stderr, "从文件中加载数据到容器失败\n");
    }
#elif ENABLE_SKIPLIST
    if(kv_persistence_load_to_container(g_kv_persist_handle, &global_skiplist)) {
        fprintf(stderr, "从文件中加载数据到容器失败\n");
    }
#else
    (void)g_kv_persist_handle; // no container enabled
#endif
    // 注册信号处理
    kv_flush_sigchld_init(); // 注册 SIGCHLD，用于回收刷盘子进程
    signal(SIGINT, signal_int_hander);

    return 0;
}
#endif

#if ENABLE_FULL_PERSISTENCE
void kv_persist_destroy() {
    if(!g_kv_persist_handle) {
        fprintf(stderr, "句柄为空，无法销毁");
    }

    kv_persistence_destroy(g_kv_persist_handle);
}
#endif

#if ENABLE_INCR_PERSISTENCE
int kv_incr_persist_init(const char* incr_filename) {
    if(g_kv_incr_persist_handle) {
        fprintf(stderr, "增量持久化句柄已初始化\n");
        return -1;
    }
    g_kv_incr_persist_handle = kv_Ipersistence_create(incr_filename);
    if(!g_kv_incr_persist_handle) {
        fprintf(stderr, "增量持久化句柄创建失败\n");
        return -1;
    }

    // printf("对象地址为: %p\n", g_kv_incr_persist_handle);
    // 默认打开读文件流
    if(kv_Ipersistence_open_read(g_kv_incr_persist_handle)) {
        fprintf(stderr, "警告，初始化打开读文件流失败\n");
    }

    // 从文件中读取数据，同步到已启用的容器中
#if ENABLE_ARRAY
    if(kv_Ipersistence_load_to_container(g_kv_incr_persist_handle, &global_array)) {
        fprintf(stderr, "从文件中加载数据到容器失败\n");
    }
#elif ENABLE_RBTREE
    if(kv_Ipersistence_load_to_container(g_kv_incr_persist_handle, &global_rbtree)) {
        fprintf(stderr, "从文件中加载数据到容器失败\n");
    }
#elif ENABLE_HASH
    if(kv_Ipersistence_load_to_container(g_kv_incr_persist_handle, &global_hash)) {
        fprintf(stderr, "从文件中加载数据到容器失败\n");
    }
#elif ENABLE_SKIPLIST
    if(kv_Ipersistence_load_to_container(g_kv_incr_persist_handle, &global_skiplist)) {
        fprintf(stderr, "从文件中加载数据到容器失败\n");
    }
#else
    (void)g_kv_incr_persist_handle; // no container enabled
#endif
    // 注册信号处理
    signal(SIGINT, signal_int_hander_incr);

    return 0;
}
#endif

#if ENABLE_INCR_PERSISTENCE
void kv_incr_persist_destroy() {
    if(!g_kv_incr_persist_handle) {
        fprintf(stderr, "句柄为空，无法销毁");
    }

    kv_persistence_destroy(g_kv_incr_persist_handle);
}
#endif


void kv_printf(const char* key, const char* value, void* arg) {
    printf("key --> %s    value --> %s\n", key, value);
}

int main(int argc, char *argv[]) {

	if (argc != 2) return -1;

    printf("程序就绪，任意键继续\n");
    getchar();

    // 初始化内存池
    #if ENABLE_MEMPOOL
        global_mempool = KVS_L2_ALLOC_GET(16, 2, 4);
        if(!global_mempool) {
            printf("全局内存池为空\n");
        }else {
            printf("全局内存池成功%p\n", global_mempool);
        }
    #endif

	int port = atoi(argv[1]);

	init_kvengine();
    #if ENABLE_FULL_PERSISTENCE
    kv_persist_init(g_full_filename);
    #endif
    #if ENABLE_INCR_PERSISTENCE
    if(kv_incr_persist_init(g_incr_filename)) {
        printf("增量持久化句柄初始化失败");
    }
    #endif

    // 打印容器数据（根据启用的容器类型选择全局容器）
// #if ENABLE_ARRAY
//     kvs_container_foreach((kvs_container_t*)&global_array, kv_printf, NULL);
// #elif ENABLE_RBTREE
//     kvs_container_foreach((kvs_container_t*)&global_rbtree, kv_printf, NULL);
// #elif ENABLE_HASH
//     kvs_container_foreach((kvs_container_t*)&global_hash, kv_printf, NULL);
// #elif ENABLE_SKIPLIST
//     kvs_container_foreach((kvs_container_t*)&global_skiplist, kv_printf, NULL);
// #else
//     // no container enabled
// #endif
	

#if (NETWORK_SELECT == NETWORK_REACTOR)
	reactor_start(port, kvs_protocol);  //
#elif (NETWORK_SELECT == NETWORK_URING)
	uring_start(port, kvs_protocol);
#elif (NETWORK_SELECT == NETWORK_NTYCO)
	ntyco_start(port, kvs_protocol);
#endif

	dest_kvengine();
#if ENABLE_FULL_PERSISTENCE
    kv_persist_destroy();
    #endif
#if ENABLE_INCR_PERSISTENCE
    kv_incr_persist_destroy();
#endif

#if ENABLE_MEMPOOL
    kvs_l2_alloc_destroy(global_mempool);
#endif
}


