


#ifndef __KV_STORE_H__
#define __KV_STORE_H__


#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <assert.h>
#include <stddef.h>
#include <stdint.h>

// 网络层定义宏
#define NETWORK_REACTOR 	0
#define NETWORK_URING		1
#define NETWORK_NTYCO		2

// 选择网路层组件
#define NETWORK_SELECT		NETWORK_NTYCO

// 最大 token数
#define KVS_MAX_TOKENS		128

// 容器组件选择
#define KVS_CONTAINER       0x2

#define ENABLE_ARRAY		KVS_CONTAINER & 0x1
#define ENABLE_RBTREE		KVS_CONTAINER & 0x2
#define ENABLE_HASH			KVS_CONTAINER & 0x4
#define ENABLE_SKIPLIST	    KVS_CONTAINER & 0x8

// 从机/主机指令集数量
#define KVS_CMD_MASTER_NUM  3    // 主机：SET/DEL/MOD
#define KVS_CMD_SLAVE_NUM   5    // 从机：SET/DEL/MOD/GET/EXIST

// 内存池控制宏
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

typedef int (*msg_handler)(char *msg, int length, char *response);


extern int reactor_start(unsigned short port, msg_handler handler);
extern int uring_start(unsigned short port, msg_handler handler);
extern int ntyco_start(unsigned short port, msg_handler handler);

// 主机同步给从机的接口
extern int sync_data_to_slaves(const char *data, int len);
extern int sync_data_to_slave(const char *data, int len);
extern int slave_ntyco_start(unsigned short port, msg_handler handler);
extern int host_ntyco_start(unsigned short port, msg_handler handler);


#if ENABLE_ARRAY

typedef struct kvs_array_item_s {
	char *key;
	char *value;
} kvs_array_item_t;

#define KVS_ARRAY_SIZE		4096

typedef struct kvs_array_s {
	kvs_array_item_t *table;
	int idx;
	int total;
} kvs_array_t;

int kvs_array_create(kvs_array_t *inst);
void kvs_array_destory(kvs_array_t *inst);

int kvs_array_set(kvs_array_t *inst, char *key, char *value);
char* kvs_array_get(kvs_array_t *inst, char *key);
int kvs_array_del(kvs_array_t *inst, char *key);
int kvs_array_mod(kvs_array_t *inst, char *key, char *value);
int kvs_array_exist(kvs_array_t *inst, char *key);

#endif




#if ENABLE_RBTREE


// 红黑树节点结构（适配KV存储，key为字符串，value为字符串）
typedef struct rb_node_s {
    uint8_t color;                  // 节点颜色：0=红，1=黑
    struct rb_node_s *parent;       // 父节点
    struct rb_node_s *left;         // 左孩子
    struct rb_node_s *right;        // 右孩子
    char key[32];                   // KV的key
    char value[64];                 // KV的value
} rb_node_t;

// 红黑树根节点
typedef struct rb_root_s {
    rb_node_t *node;
} rb_root_t;


typedef rb_root_t kvs_rbtree_t;

int kvs_rbtree_create(kvs_rbtree_t *inst);
void kvs_rbtree_destory(kvs_rbtree_t *inst);

int kvs_rbtree_set(kvs_rbtree_t *inst, char *key, char *value);
char* kvs_rbtree_get(kvs_rbtree_t *inst, char *key);
int kvs_rbtree_del(kvs_rbtree_t *inst, char *key);
int kvs_rbtree_mod(kvs_rbtree_t *inst, char *key, char *value);
int kvs_rbtree_exist(kvs_rbtree_t *inst, char *key);


#endif



#if ENABLE_HASH

/*************************************************************************
 * 哈希表配置（可根据需求调整）
 *************************************************************************/
#define HT_INIT_BUCKETS 16    // 初始桶数量（2的幂，便于位运算优化）
#define HT_LOAD_FACTOR 2.0f   // 负载因子阈值（>2触发重哈希）
#define HT_EXPAND_FACTOR 2    // 重哈希时桶数量扩容倍数

/*************************************************************************
 * 哈希表核心结构定义
 *************************************************************************/
// 哈希节点（链地址法解决冲突）
typedef struct ht_node {
    char *key;                // 键（动态拷贝，避免外部依赖）
    char *value;              // 值（动态拷贝）
    struct ht_node *next;     // 下一个节点（链表）
} ht_node_t;

// 哈希表实例（对齐红黑树的kvs_rbtree_t）
typedef struct {
    ht_node_t **buckets;      // 桶数组（二级指针）
    uint32_t bucket_count;    // 当前桶数量
    uint32_t node_count;      // 已存储节点数（用于计算负载因子）
} kvs_htable_t;

int kvs_hash_create(kvs_htable_t *inst);
void kvs_hash_destory(kvs_htable_t *inst);

int kvs_hash_set(kvs_htable_t *inst, char *key, char *value);
char* kvs_hash_get(kvs_htable_t *inst, char *key);
int kvs_hash_del(kvs_htable_t *inst, char *key);
int kvs_hash_mod(kvs_htable_t *inst, char *key, char *value);
int kvs_hash_exist(kvs_htable_t *inst, char *key);

#endif

#if ENABLE_SKIPLIST
/*************************************************************************
 * 跳跃表核心配置（参考Redis设计）
 *************************************************************************/
#define SKIPLIST_MAX_LEVEL 16    // 跳跃表最大层数（Redis默认32，这里选16足够）
#define SKIPLIST_P 0.25f         // 随机层数的概率因子（每往上一层概率×0.25）

/*************************************************************************
 * 跳跃表核心结构定义
 *************************************************************************/
// 跳跃表节点结构
typedef struct skip_node {
    char *key;                     // 键（动态拷贝，避免外部依赖）
    char *value;                   // 值（动态拷贝）
    uint32_t level;                // 当前节点的层数
    struct skip_node *forward[];   // 柔性数组：各层的前进指针（变长）
} skip_node_t;

// 跳跃表实例（对齐红黑树的kvs_skiplist_t）
typedef struct {
    uint32_t max_level;            // 跳跃表当前最大层数
    uint32_t size;                 // 节点总数
    skip_node_t *header;           // 头节点（哨兵节点，不存储数据）
} kvs_skiplist_t;

int kvs_skiplist_create(kvs_skiplist_t *inst);
void kvs_skiplist_destory(kvs_skiplist_t *inst);

int kvs_skiplist_set(kvs_skiplist_t *inst, char *key, char *value);
char* kvs_skiplist_get(kvs_skiplist_t *inst, char *key);
int kvs_skiplist_del(kvs_skiplist_t *inst, char *key);
int kvs_skiplist_mod(kvs_skiplist_t *inst, char *key, char *value);
int kvs_skiplist_exist(kvs_skiplist_t *inst, char *key);


#endif


#if ENABLE_ARRAY
extern kvs_array_t global_array;
#endif
#if ENABLE_RBTREE
extern kvs_rbtree_t global_rbtree;
#endif
#if ENABLE_HASH
extern kvs_htable_t global_hash;
#endif
#if ENABLE_SKIPLIST
extern kvs_skiplist_t global_skiplist;
#endif

// 主控制宏：定义持久化模式（位掩码组合）
#define KVS_PERSISTENCE_MODE    0x3  // 0x1=全量 0x2=增量 0x3 全部启用

#define ENABLE_FULL_PERSISTENCE  (KVS_PERSISTENCE_MODE & 0x1)  // 开启全量模式
#define ENABLE_INCR_PERSISTENCE  (KVS_PERSISTENCE_MODE & 0x2)  // 开启增量模式

#if ENABLE_FULL_PERSISTENCE
// 刷盘接口
int kv_persist_flush();
#endif

// 容器创建接口
int init_kvengine(void);

// 容器销毁接口
void dest_kvengine(void);

#if ENABLE_FULL_PERSISTENCE
// 初始化/销毁持久化+缓冲
int kv_persist_init(const char* full_filename);
void kv_persist_destroy();
#endif

#if ENABLE_INCR_PERSISTENCE
// 指令初始化/销毁持久化+缓冲
int kv_incr_persist_init(const char* full_filename);
void kv_incr_persist_destroy();
#endif


#endif



