#ifndef KVS_CONTAINER_ADAPTER_H
#define KVS_CONTAINER_ADAPTER_H

// 兼容C++：将核心C头包含在 extern "C" 区域
#ifdef __cplusplus
extern "C" {
#endif

// 引入你的容器核心头文件
#include "kv_strore.h"

/*************************************************************************
 * 统一容器句柄（通过条件编译映射到具体容器类型）
 *************************************************************************/
#if ENABLE_ARRAY
typedef kvs_array_t kvs_container_t;
#elif ENABLE_RBTREE
typedef kvs_rbtree_t kvs_container_t;
#elif ENABLE_HASH
typedef kvs_htable_t kvs_container_t;
#elif ENABLE_SKIPLIST
typedef kvs_skiplist_t kvs_container_t;
#endif

/*************************************************************************
 * 统一容器操作接口（条件编译适配具体容器的原生方法）
 *************************************************************************/
// 创建容器（适配对应容器的create方法）
static inline int kvs_container_create(kvs_container_t *inst) {
    #if ENABLE_ARRAY
    return kvs_array_create(inst);
    #elif ENABLE_RBTREE
    return kvs_rbtree_create(inst);
    #elif ENABLE_HASH
    return kvs_hash_create(inst);
    #elif ENABLE_SKIPLIST
    return kvs_skiplist_create(inst);
    #endif
}

// 销毁容器（适配对应容器的destory方法）
static inline void kvs_container_destroy(kvs_container_t *inst) {
    #if ENABLE_ARRAY
    kvs_array_destory(inst);
    #elif ENABLE_RBTREE
    kvs_rbtree_destory(inst);
    #elif ENABLE_HASH
    kvs_hash_destory(inst);
    #elif ENABLE_SKIPLIST
    kvs_skiplist_destory(inst);
    #endif
}

// 设置KV对（适配对应容器的set方法）
static inline int kvs_container_set(kvs_container_t *inst, char *key, char *value) {
    #if ENABLE_ARRAY
    return kvs_array_set(inst, key, value);
    #elif ENABLE_RBTREE
    return kvs_rbtree_set(inst, key, value);
    #elif ENABLE_HASH
    return kvs_hash_set(inst, key, value);
    #elif ENABLE_SKIPLIST
    return kvs_skiplist_set(inst, key, value);
    #endif
}

// 获取KV对（适配对应容器的get方法）
static inline char* kvs_container_get(kvs_container_t *inst, char *key) {
    #if ENABLE_ARRAY
    return kvs_array_get(inst, key);
    #elif ENABLE_RBTREE
    return kvs_rbtree_get(inst, key);
    #elif ENABLE_HASH
    return kvs_hash_get(inst, key);
    #elif ENABLE_SKIPLIST
    return kvs_skiplist_get(inst, key);
    #endif
}

// 删除KV对（适配对应容器的del方法）
static inline int kvs_container_del(kvs_container_t *inst, char *key) {
    #if ENABLE_ARRAY
    return kvs_array_del(inst, key);
    #elif ENABLE_RBTREE
    return kvs_rbtree_del(inst, key);
    #elif ENABLE_HASH
    return kvs_hash_del(inst, key);
    #elif ENABLE_SKIPLIST
    return kvs_skiplist_del(inst, key);
    #endif
}

// 修改KV对（适配对应容器的mod方法）
static inline int kvs_container_mod(kvs_container_t *inst, char *key, char *value) {
    #if ENABLE_ARRAY
    return kvs_array_mod(inst, key, value);
    #elif ENABLE_RBTREE
    return kvs_rbtree_mod(inst, key, value);
    #elif ENABLE_HASH
    return kvs_hash_mod(inst, key, value);
    #elif ENABLE_SKIPLIST
    return kvs_skiplist_mod(inst, key, value);
    #endif
}

// 检查KV是否存在（适配对应容器的exist方法）
static inline int kvs_container_exist(kvs_container_t *inst, char *key) {
    #if ENABLE_ARRAY
    return kvs_array_exist(inst, key);
    #elif ENABLE_RBTREE
    return kvs_rbtree_exist(inst, key);
    #elif ENABLE_HASH
    return kvs_hash_exist(inst, key);
    #elif ENABLE_SKIPLIST
    return kvs_skiplist_exist(inst, key);
    #endif
}

// 遍历接口交给持久化层实现好处比较大
// 交给kv引擎层实现，弊端比较多，比如在实际调用的时候
// 参数的匹配就是一个问题
// 比如用户定义

/*************************************************************************
 * 遍历容器的通用回调定义（供持久化层全量读写）
 *************************************************************************/
// 遍历回调函数类型（适配所有容器的遍历逻辑）
typedef void (*kvs_container_foreach_cb)(const char *key, const char *value, void *arg);

// 容器遍历方法
int kvs_container_foreach(kvs_container_t *inst, kvs_container_foreach_cb cb, void *arg);

#ifdef __cplusplus
}
#endif

#endif // KVS_CONTAINER_ADAPTER_H