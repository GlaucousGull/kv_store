
#include "kv_strore.h"
#if ENABLE_ARRAY
#include <stdio.h>
#include <string.h>
kvs_array_t global_array;


int kvs_array_create(kvs_array_t* inst) {
    if(!inst) return -1;
    if(inst->table) {
        printf("table has alloc\n");
        return -1;
    }
    // 1. 分配内存
    inst->table = kvs_malloc(KVS_ARRAY_SIZE * sizeof(kvs_array_item_t));
    if(!inst->table) {
        perror("kvs_malloc table failed"); // 新增：打印错误原因
        return -1;
    }
    // 2. 关键修复：将table所有元素的key/value初始化为NULL（脏内存→干净）
    memset(inst->table, 0, KVS_ARRAY_SIZE * sizeof(kvs_array_item_t));
    
    inst->idx = 0;
    inst->total = 0;
    return 0;
}

void kvs_array_destory(kvs_array_t* inst) {
    if(!inst) return;
    if(inst->table) {
        for (int i = 0; i < inst->total; i++) {
            kvs_free(inst->table[i].key);
            kvs_free(inst->table[i].value);
        }
        kvs_free(inst->table);
        inst->table = NULL;
    }
    inst->idx = 0;
    inst->total = 0;
}

int kvs_array_set(kvs_array_t* inst, char* key, char* value) {
    if(inst == NULL || key == NULL || value == NULL) return -1;
    if(inst->table == NULL) return -3;
    if(inst->total >= KVS_ARRAY_SIZE) return -1;

    // 新增：检查key是否已存在
    for(int i = 0; i < KVS_ARRAY_SIZE; i++) {
        if(inst->table[i].key != NULL && strcmp(inst->table[i].key, key) == 0) {
            return 1; // 已存在返回1 → 分流器返回EXIST
        }
    }

    // 原有插入逻辑不变
    char* kcopy = kvs_malloc(strlen(key) + 1);
    if(kcopy == NULL) return -2;
    strcpy(kcopy, key);
    char* kvalue = kvs_malloc(strlen(value) + 1);
    if(kvalue == NULL) {
        kvs_free(kcopy);
        return -2;
    }
    strcpy(kvalue, value);

    for(int i = 0; i < KVS_ARRAY_SIZE; i++) {
        if(inst->table[i].key == NULL) {
            inst->table[i].key = kcopy;
            inst->table[i].value = kvalue;
            inst->total++;
            return 0; // 成功返回0 → 分流器返回OK
        }
    }

    kvs_free(kcopy);
    kvs_free(kvalue);
    return -1;
}

char* kvs_array_get(kvs_array_t* inst, char* key) {
    if(inst == NULL || key == NULL || inst->table == NULL) return NULL;
    for(int i = 0; i < inst->total; i++) {
        if(inst->table[i].key != NULL && strcmp(inst->table[i].key, key) == 0) {
            return inst->table[i].value;
        }
    }
    return NULL;
}

int kvs_array_del(kvs_array_t* inst, char* key) {
    if(inst == NULL || key == NULL || inst->table == NULL) return -1; // 错误返回-1
    if(inst->total == 0) {
        return KVS_ARRAY_SIZE;
    }
    for(int i = 0; i < KVS_ARRAY_SIZE; i++) { // 遍历整个数组，而非inst->total
        if(inst->table[i].key != NULL && strcmp(inst->table[i].key, key) == 0) {
            // 释放内存
            kvs_free(inst->table[i].key);
            kvs_free(inst->table[i].value);
            // 置空，方便后续复用
            inst->table[i].key = NULL;
            inst->table[i].value = NULL;
            if(inst->total - 1 == i) {
                inst->total--;
            }
            return 0; // 删除成功 → 分流器ret==0返回OK
        }
    }
    return 1; // 不存在 → 分流器ret>0返回NO EXIST
}

int kvs_array_mod(kvs_array_t* inst, char* key, char* value) {
    if(inst == NULL || key == NULL || value == NULL || inst->table == NULL) return -1; // 错误返回-1
    for(int i = 0; i < KVS_ARRAY_SIZE; i++) {
        if(inst->table[i].key != NULL && strcmp(inst->table[i].key, key) == 0) {
            // 找到key，修改value
            kvs_free(inst->table[i].value);
            char* new_value = kvs_malloc(strlen(value) + 1);
            if (new_value == NULL) return -2;
            strcpy(new_value, value);
            inst->table[i].value = new_value;
            return 0; // 修改成功 → 分流器返回OK
        }
    }
    return 1; // 没找到key（不存在）→ 分流器返回NO EXIST
}

int kvs_array_exist(kvs_array_t* inst, char* key) {
    char* str = kvs_array_get(inst, key);
    if(!str) {
        return 1; // 不存在
    }
    return 0; // 存在
}


#endif