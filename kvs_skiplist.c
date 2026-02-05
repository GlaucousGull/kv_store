#include "kv_strore.h"
#if ENABLE_SKIPLIST

#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include <time.h>
kvs_skiplist_t global_skiplist;

/*************************************************************************
 * 内部辅助函数
 *************************************************************************/

/**
 * @brief 随机生成节点的层数（核心逻辑）
 * @return 1~SKIPLIST_MAX_LEVEL之间的随机层数
 */
static uint32_t skip_rand_level(void) {
    uint32_t level = 1;
    // 按概率因子生成层数，最多到最大层数
    while (rand() < RAND_MAX * SKIPLIST_P && level < SKIPLIST_MAX_LEVEL) {
        level++;
    }
    return level;
}

/**
 * @brief 创建跳跃表节点（内部）
 * @param key 键
 * @param value 值
 * @param level 节点层数
 * @return 节点指针/NULL（内存失败）
 */
static skip_node_t *skip_create_node(const char *key, const char *value, uint32_t level) {
    if (key == NULL || value == NULL || level == 0 || level > SKIPLIST_MAX_LEVEL) {
        return NULL;
    }

    size_t node_size = sizeof(skip_node_t) + level * sizeof(skip_node_t *);
    skip_node_t *node = (skip_node_t *)malloc(node_size);
    if (node == NULL) return NULL;

    // 强制保证key/value非空（哪怕传入空字符串）
    node->key = (char *)malloc(strlen(key) + 1);
    if (node->key == NULL) { free(node); return NULL; }
    strcpy(node->key, key);

    node->value = (char *)malloc(strlen(value) + 1);
    if (node->value == NULL) { free(node->key); free(node); return NULL; }
    strcpy(node->value, value);

    node->level = level;
    for (uint32_t i = 0; i < level; i++) {
        node->forward[i] = NULL;
    }

    return node;
}

/**
 * @brief 释放跳跃表节点（内部）
 * @param node 节点指针
 */
static void skip_free_node(skip_node_t *node) {
    if (node == NULL) return;
    free(node->key);
    free(node->value);
    free(node);
}

/**
 * @brief 查找key的前置节点（用于插入/删除）
 * @param inst 跳跃表实例
 * @param key 目标键
 * @param update 输出参数：各层的前置节点指针数组
 * @return 找到返回节点指针，否则返回NULL
 */
static skip_node_t *skip_find_node(kvs_skiplist_t *inst, const char *key, skip_node_t **update) {
    if (inst == NULL || key == NULL || update == NULL) return NULL;

    skip_node_t *curr = inst->header;
    // 从最高层开始向下查找
    for (int32_t i = inst->max_level - 1; i >= 0; i--) {
        // 找到当前层的最后一个小于key的节点
        while (curr->forward[i] != NULL && strcmp(curr->forward[i]->key, key) < 0) {
            curr = curr->forward[i];
        }
        update[i] = curr; // 记录当前层的前置节点
    }
    // 检查最底层的下一个节点是否是目标key
    curr = curr->forward[0];
    if (curr != NULL && strcmp(curr->key, key) == 0) {
        return curr;
    }
    return NULL;
}

/*************************************************************************
 * 对外接口（完全对齐红黑树/哈希表接口标准）
 *************************************************************************/

/**
 * @brief 创建跳跃表实例
 * @param inst 跳跃表实例指针
 * @return 0-成功，-1-失败
 */
int kvs_skiplist_create(kvs_skiplist_t *inst) {
    if (inst == NULL) return -1;
    // 初始化随机数种子（保证层数随机）
    srand((unsigned int)time(NULL));

    // 创建头节点：传入非空的空字符串，避免NULL
    inst->header = skip_create_node("", "", SKIPLIST_MAX_LEVEL);
    if (inst->header == NULL) {
        printf("skiplist header create failed!\n");
        return -1; // 明确返回失败，让上层感知
    }

    inst->max_level = 1;
    inst->size = 0;
    return 0;
}

/**
 * @brief 销毁跳跃表实例
 * @param inst 跳跃表实例指针
 */
void kvs_skiplist_destory(kvs_skiplist_t *inst) {
    if (inst == NULL || inst->header == NULL) return;

    // 遍历所有节点并释放（从最底层开始）
    skip_node_t *curr = inst->header->forward[0];
    skip_node_t *next = NULL;
    while (curr != NULL) {
        next = curr->forward[0];
        skip_free_node(curr);
        curr = next;
    }

    // 释放头节点
    skip_free_node(inst->header);

    // 重置实例状态
    inst->header = NULL;
    inst->max_level = 0;
    inst->size = 0;
}

/**
 * @brief 设置KV对（新增）
 * @param inst 跳跃表实例
 * @param key 键
 * @param value 值
 * @return 0-成功，-1-key已存在/参数错误/内存失败
 */
int kvs_skiplist_set(kvs_skiplist_t *inst, char *key, char *value) {
    if (inst == NULL || key == NULL || value == NULL || inst->header == NULL) {
        return -3;
    }

    // 存储各层的前置节点
    skip_node_t *update[SKIPLIST_MAX_LEVEL] = {NULL};
    // 检查key是否已存在
    skip_node_t *node = skip_find_node(inst, key, update);
    if (node != NULL) {
        return -1; // key已存在，返回-1（对齐红黑树逻辑）
    }

    // 1. 随机生成新节点的层数
    uint32_t level = skip_rand_level();

    // 2. 如果新层数超过当前最大层数，补充update数组
    if (level > inst->max_level) {
        for (uint32_t i = inst->max_level; i < level; i++) {
            update[i] = inst->header;
        }
        inst->max_level = level; // 更新跳跃表最大层数
    }

    // 3. 创建新节点
    node = skip_create_node(key, value, level);
    if (node == NULL) return -2;

    // 4. 调整各层的前进指针，插入新节点
    for (uint32_t i = 0; i < level; i++) {
        node->forward[i] = update[i]->forward[i];
        update[i]->forward[i] = node;
    }

    // 5. 更新节点数
    inst->size++;

    return 0;
}

/**
 * @brief 获取指定key的value
 * @param inst 跳跃表实例
 * @param key 键
 * @return value指针/NULL（key不存在/参数错误）
 */
char* kvs_skiplist_get(kvs_skiplist_t *inst, char *key) {
    if (inst == NULL || key == NULL || inst->header == NULL) {
        return NULL;
    }

    // 存储各层的前置节点（仅用于查找，无需实际使用）
    skip_node_t *update[SKIPLIST_MAX_LEVEL] = {NULL};
    // 查找目标节点
    skip_node_t *node = skip_find_node(inst, key, update);
    if (node != NULL) {
        return node->value; // 返回value（注意：不要free，由跳跃表管理）
    }

    return NULL; // key不存在
}

/**
 * @brief 删除指定key的KV对
 * @param inst 跳跃表实例
 * @param key 键
 * @return 0-成功，-1-key不存在/参数错误
 */
int kvs_skiplist_del(kvs_skiplist_t *inst, char *key) {
    if (inst == NULL || key == NULL || inst->header == NULL) {
        return -1;
    }

    // 存储各层的前置节点
    skip_node_t *update[SKIPLIST_MAX_LEVEL] = {NULL};
    // 查找目标节点
    skip_node_t *node = skip_find_node(inst, key, update);
    if (node == NULL) {
        return -1; // key不存在
    }

    // 1. 调整各层的前进指针，移除节点
    for (uint32_t i = 0; i < node->level; i++) {
        update[i]->forward[i] = node->forward[i];
    }

    // 2. 更新跳跃表的最大层数（如果删除的是最高层节点）
    while (inst->max_level > 1 && inst->header->forward[inst->max_level - 1] == NULL) {
        inst->max_level--;
    }

    // 3. 释放节点内存，更新节点数
    skip_free_node(node);
    inst->size--;

    return 0; // 删除成功
}

/**
 * @brief 修改指定key的value
 * @param inst 跳跃表实例
 * @param key 键
 * @param value 新值
 * @return 0-成功，-1-key不存在/参数错误
 */
int kvs_skiplist_mod(kvs_skiplist_t *inst, char *key, char *value) {
    if (inst == NULL || key == NULL || value == NULL || inst->header == NULL) {
        return -3;
    }

    // 存储各层的前置节点（仅用于查找）
    skip_node_t *update[SKIPLIST_MAX_LEVEL] = {NULL};
    // 查找目标节点
    skip_node_t *node = skip_find_node(inst, key, update);
    if (node == NULL) {
        return -2; // key不存在
    }

    // 重新分配value内存（适配新值长度）
    char *new_value = (char *)realloc(node->value, strlen(value) + 1);
    if (new_value == NULL) return -1;
    node->value = new_value;
    strcpy(node->value, value);

    return 0; // 修改成功
}

/**
 * @brief 检查key是否存在
 * @param inst 跳跃表实例
 * @param key 键
 * @return 0-存在，-1-不存在/参数错误
 */
int kvs_skiplist_exist(kvs_skiplist_t *inst, char *key) {
    if (inst == NULL || key == NULL || inst->header == NULL) {
        return -1;
    }

    // 存储各层的前置节点（仅用于查找）
    skip_node_t *update[SKIPLIST_MAX_LEVEL] = {NULL};
    // 查找目标节点
    skip_node_t *node = skip_find_node(inst, key, update);
    
    return node != NULL ? 0 : -1; // 存在返回0，不存在返回-1
}

#endif