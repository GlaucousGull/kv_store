
#include "kv_strore.h"
#if ENABLE_HASH

#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "kv_strore.h"
kvs_htable_t global_hash;

/*************************************************************************
 * 内部辅助函数
 *************************************************************************/

/**
 * @brief 字符串哈希函数（DJB2，高效且分布均匀）
 * @param key 字符串key
 * @return 哈希值
 */
static uint32_t ht_hash(const char *key) {
    if (key == NULL) return 0;
    uint32_t hash = 5381;
    int c;
    while ((c = *key++)) {
        hash = ((hash << 5) + hash) + c; // hash * 33 + c
    }
    return hash;
}

/**
 * @brief 创建单个哈希节点（内部）
 * @param key 键
 * @param value 值
 * @return 节点指针/NULL（内存失败）
 */
static ht_node_t *ht_create_node(const char *key, const char *value) {
    if (key == NULL || value == NULL) return NULL;
    
    ht_node_t *node = (ht_node_t *)kvs_malloc(sizeof(ht_node_t));
    if (node == NULL) return NULL;
    
    // 动态拷贝key/value，避免外部内存释放导致问题
    node->key = (char *)kvs_malloc(strlen(key) + 1);
    node->value = (char *)kvs_malloc(strlen(value) + 1);
    if (node->key == NULL || node->value == NULL) {
        kvs_free(node->key);
        kvs_free(node->value);
        kvs_free(node);
        return NULL;
    }
    strcpy(node->key, key);
    strcpy(node->value, value);
    node->next = NULL;
    
    return node;
}

/**
 * @brief 释放单个哈希节点（内部）
 * @param node 节点指针
 */
static void ht_kvs_free_node(ht_node_t *node) {
    if (node == NULL) return;
    kvs_free(node->key);
    kvs_free(node->value);
    kvs_free(node);
}

/**
 * @brief 重哈希（扩容桶数组并重新分布节点）
 * @param inst 哈希表实例
 * @return 0-成功，-1-失败
 */
static int ht_rehash(kvs_htable_t *inst) {
    if (inst == NULL || inst->buckets == NULL) return -1;

    // 1. 保存旧桶信息
    ht_node_t **old_buckets = inst->buckets;
    uint32_t old_bucket_count = inst->bucket_count;

    // 2. 计算新桶数量（扩容2倍）
    uint32_t new_bucket_count = old_bucket_count * HT_EXPAND_FACTOR;
    ht_node_t **new_buckets = (ht_node_t **)calloc(new_bucket_count, sizeof(ht_node_t *));
    if (new_buckets == NULL) return -1;

    // 3. 遍历旧桶，重新哈希所有节点到新桶
    for (uint32_t i = 0; i < old_bucket_count; i++) {
        ht_node_t *curr = old_buckets[i];
        while (curr != NULL) {
            ht_node_t *next = curr->next; // 保存下一个节点（避免链表断裂）
            
            // 计算新桶索引
            uint32_t new_idx = ht_hash(curr->key) % new_bucket_count;
            // 头插法插入新桶
            curr->next = new_buckets[new_idx];
            new_buckets[new_idx] = curr;
            
            curr = next;
        }
    }

    // 4. 释放旧桶数组，更新哈希表信息
    kvs_free(old_buckets);
    inst->buckets = new_buckets;
    inst->bucket_count = new_bucket_count;

    printf("[HT] rehash success: old_buckets=%u, new_buckets=%u\n", 
           old_bucket_count, new_bucket_count);
    return 0;
}

/**
 * @brief 检查负载因子，触发重哈希（内部）
 * @param inst 哈希表实例
 * @return 0-无需重哈希/重哈希成功，-1-重哈希失败
 */
static int ht_check_load_factor(kvs_htable_t *inst) {
    if (inst == NULL) return -1;
    
    // 计算负载因子 = 节点数 / 桶数
    float load_factor = (float)inst->node_count / inst->bucket_count;
    if (load_factor > HT_LOAD_FACTOR) {
        // 负载因子超标，触发重哈希
        return ht_rehash(inst);
    }
    return 0;
}

/*************************************************************************
 * 对外接口（完全对齐红黑树接口标准）
 *************************************************************************/

/**
 * @brief 创建哈希表实例
 * @param inst 哈希表实例指针
 * @return 0-成功，-1-失败
 */
int kvs_hash_create(kvs_htable_t *inst) {
    if (inst == NULL) return -1;

    // 初始化桶数组（calloc自动置NULL）
    inst->buckets = (ht_node_t **)calloc(HT_INIT_BUCKETS, sizeof(ht_node_t *));
    if (inst->buckets == NULL) return -1;
    
    inst->bucket_count = HT_INIT_BUCKETS;
    inst->node_count = 0;
    
    return 0;
}

/**
 * @brief 销毁哈希表实例
 * @param inst 哈希表实例指针
 */
void kvs_hash_destory(kvs_htable_t *inst) {
    if (inst == NULL || inst->buckets == NULL) return;

    // 1. 释放所有节点
    for (uint32_t i = 0; i < inst->bucket_count; i++) {
        ht_node_t *curr = inst->buckets[i];
        while (curr != NULL) {
            ht_node_t *next = curr->next;
            ht_kvs_free_node(curr);
            curr = next;
        }
    }

    // 2. 释放桶数组
    kvs_free(inst->buckets);
    
    // 3. 重置实例状态
    inst->buckets = NULL;
    inst->bucket_count = 0;
    inst->node_count = 0;
}

/**
 * @brief 设置KV对（新增）
 * @param inst 哈希表实例
 * @param key 键
 * @param value 值
 * @return 0-成功，-1-key已存在/参数错误/内存失败
 */
int kvs_hash_set(kvs_htable_t *inst, char *key, char *value) {
    if (inst == NULL || key == NULL || value == NULL || inst->buckets == NULL) {
        return -1;
    }

    // 1. 计算桶索引
    uint32_t idx = ht_hash(key) % inst->bucket_count;

    // 2. 检查key是否已存在
    ht_node_t *curr = inst->buckets[idx];
    while (curr != NULL) {
        if (strcmp(curr->key, key) == 0) {
            return -1; // key已存在，返回-1（对齐红黑树逻辑）
        }
        curr = curr->next;
    }

    // 3. 创建新节点，头插法插入链表
    ht_node_t *new_node = ht_create_node(key, value);
    if (new_node == NULL) return -1;
    new_node->next = inst->buckets[idx];
    inst->buckets[idx] = new_node;

    // 4. 更新节点数，检查负载因子
    inst->node_count++;
    if (ht_check_load_factor(inst) != 0) {
        // 重哈希失败，回滚（删除刚插入的节点）
        inst->buckets[idx] = new_node->next;
        ht_kvs_free_node(new_node);
        inst->node_count--;
        return -1;
    }

    return 0;
}

/**
 * @brief 获取指定key的value
 * @param inst 哈希表实例
 * @param key 键
 * @return value指针/NULL（key不存在/参数错误）
 */
char* kvs_hash_get(kvs_htable_t *inst, char *key) {
    if (inst == NULL || key == NULL || inst->buckets == NULL) {
        return NULL;
    }

    // 1. 计算桶索引
    uint32_t idx = ht_hash(key) % inst->bucket_count;

    // 2. 遍历链表找key
    ht_node_t *curr = inst->buckets[idx];
    while (curr != NULL) {
        if (strcmp(curr->key, key) == 0) {
            return curr->value; // 返回value（注意：不要kvs_free，由哈希表管理）
        }
        curr = curr->next;
    }

    return NULL; // key不存在
}

/**
 * @brief 删除指定key的KV对
 * @param inst 哈希表实例
 * @param key 键
 * @return 0-成功，-1-key不存在/参数错误
 */
int kvs_hash_del(kvs_htable_t *inst, char *key) {
    if (inst == NULL || key == NULL || inst->buckets == NULL) {
        return -1;
    }

    // 1. 计算桶索引
    uint32_t idx = ht_hash(key) % inst->bucket_count;

    // 2. 遍历链表找key（需要保存前驱节点）
    ht_node_t *prev = NULL;
    ht_node_t *curr = inst->buckets[idx];
    while (curr != NULL) {
        if (strcmp(curr->key, key) == 0) {
            // 3. 找到key，删除节点
            if (prev == NULL) {
                // 头节点
                inst->buckets[idx] = curr->next;
            } else {
                // 中间/尾节点
                prev->next = curr->next;
            }
            ht_kvs_free_node(curr);
            inst->node_count--; // 更新节点数
            return 0; // 删除成功
        }
        prev = curr;
        curr = curr->next;
    }

    return -1; // key不存在
}

/**
 * @brief 修改指定key的value
 * @param inst 哈希表实例
 * @param key 键
 * @param value 新值
 * @return 0-成功，-1-key不存在/参数错误
 */
int kvs_hash_mod(kvs_htable_t *inst, char *key, char *value) {
    if (inst == NULL || key == NULL || value == NULL || inst->buckets == NULL) {
        return -1;
    }

    // 1. 计算桶索引
    uint32_t idx = ht_hash(key) % inst->bucket_count;

    // 2. 遍历链表找key
    ht_node_t *curr = inst->buckets[idx];
    while (curr != NULL) {
        if (strcmp(curr->key, key) == 0) {
            // 3. 找到key，更新value
            char *new_value = (char *)realloc(curr->value, strlen(value) + 1);
            if (new_value == NULL) return -1;
            curr->value = new_value;
            strcpy(curr->value, value);
            return 0; // 修改成功
        }
        curr = curr->next;
    }

    return -1; // key不存在
}

/**
 * @brief 检查key是否存在
 * @param inst 哈希表实例
 * @param key 键
 * @return 0-存在，-1-不存在/参数错误
 */
int kvs_hash_exist(kvs_htable_t *inst, char *key) {
    if (inst == NULL || key == NULL || inst->buckets == NULL) {
        return -1;
    }

    // 1. 计算桶索引
    uint32_t idx = ht_hash(key) % inst->bucket_count;

    // 2. 遍历链表找key
    ht_node_t *curr = inst->buckets[idx];
    while (curr != NULL) {
        if (strcmp(curr->key, key) == 0) {
            return 0; // 存在
        }
        curr = curr->next;
    }

    return -1; // 不存在
}

#endif