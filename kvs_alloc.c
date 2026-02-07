#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "kvs_alloc.h"

// 全局内存池对象
kvs_l2_alloc_cb_t* global_mempool = NULL;

// 内存池初始化
// 参数1: 总块数  参数2：单个块大小  参数3：内存对齐数（必须是2的幂次）
// 返回：内存池级别控制块指针，失败返回NULL
kvs_mempool_level_t* kvs_memory_pool_init(size_t num_blk, size_t size_blk, size_t align) {
    if (num_blk == 0 || size_blk == 0 || !MP_IS_POW2(align) || (size_blk % align) != 0) {
        return NULL;
    }

    // 总需申请字节数 = 实际块总字节数 + 对齐预留字节（保证对齐后有足够空间）
    size_t total_blk_size = size_blk * num_blk;
    size_t malloc_size = total_blk_size + (align - 1);
    void* raw_pool = malloc(malloc_size);
    if (raw_pool == NULL) {
        return NULL;
    }

    // 安全对齐基址（保证对齐后有total_blk_size字节可用）
    void* pool_base = mp_align_ptr(raw_pool, align);

    // 连接空闲块链表
    char* cur_ptr = (char*)pool_base;
    for (size_t i = 0; i < num_blk; i++) {
        if (i == num_blk - 1) {
            // 最后一个块：next置NULL，避免野指针
            *(void**)cur_ptr = NULL;
        } else {
            // 非最后一个块：指向下一个块的起始地址（冗余对齐已优化）
            *(void**)cur_ptr = cur_ptr + size_blk;
        }
        cur_ptr += size_blk;
    }

    // 分配并初始化控制块
    kvs_mempool_level_t* level = (kvs_mempool_level_t*)malloc(sizeof(kvs_mempool_level_t));
    if (level == NULL) { // 校验控制块分配是否成功
        free(raw_pool);  // 释放已申请的内存池，避免内存泄漏
        return NULL;
    }

    // 初始化控制块所有成员
    level->blk_size = size_blk;
    level->pool_total_blk = num_blk;
    level->pool_free_blk = num_blk;
    level->pool_used_blk = 0;
    level->pool_start_ptr = pool_base;
    level->free_list = pool_base;
    level->next_level = NULL;
    level->align = align;

    return level;
}

// 内存池单个块分配接口
void* kvs_mempool_alloc(kvs_mempool_level_t* level) {
    if (level == NULL) {
        printf("【错误】内存池级别指针为NULL\n");
        return NULL;
    }
    if (level->pool_free_blk == 0 || level->free_list == NULL) {
        printf("【错误】无空闲块（free_blk=%zu, free_list=%p）\n", 
               level->pool_free_blk, level->free_list);
        return NULL; // 内存池无空闲块，直接返回
    }

    // printf("获取内存块\n");
    // 定长池分配：取空闲链表头
    void* alloc_blk = level->free_list;
    // ========== 2. 防御性检查：alloc_blk 非空 ==========
    if (alloc_blk == NULL) {
        printf("【错误】空闲链表头为NULL，但pool_free_blk=%zu\n", level->pool_free_blk);
        return NULL;
    }

    // printf("ptr: alloc_blk=%p, 解引用前\n", (void**)alloc_blk);
    // 安全解引用：先检查alloc_blk是否有效（避免NULL解引用）
    void* next_free = *(void**)alloc_blk; // 空闲链表头后移
    // printf("ptr: 解引用后，next_free=%p\n", next_free);
    
    level->free_list = next_free;
    // printf("获取内存块完成\n");
    
    // printf("更新一级内存池\n");
    // 更新块数统计（确保计数不会出现负数）
    if (level->pool_free_blk > 0) {
        level->pool_free_blk--;
    } else {
        printf("【异常】pool_free_blk已为0，无法递减\n");
    }
    level->pool_used_blk++;
    // printf("【分配后】free_blk=%zu, used_blk=%zu\n", 
            // level->pool_free_blk, level->pool_used_blk);
    // printf("更新一级内存池完成\n");

    return alloc_blk;
}

// 内存池单个块释放接口
int kvs_mempool_free(kvs_mempool_level_t* level, void* blk) {
    if (level == NULL || blk == NULL || level->pool_used_blk == 0) {
        return -1; // 参数无效或无已用块
    }

    char* start = (char*)level->pool_start_ptr;
    char* end = start + (level->pool_total_blk * level->blk_size);
    // 校验地址是否有效
    if((char*)blk < start || (char*)blk >= end) return -2;
    void* blk_aligned = mp_align_ptr_down(blk, level->align);
    if(blk_aligned != blk) {
        return -3;
    }
    // 定长池释放：插回空闲链表头（O(1)操作）
    *(void**)blk = level->free_list;
    level->free_list = blk;

    // 更新块数统计
    level->pool_used_blk--;
    level->pool_free_blk++;

    return 0;
}

void kvs_mempool_destroy(kvs_mempool_level_t* level) {
    if (level == NULL) {
        return;
    }
    // 释放内存池原始空间（注意：需指向malloc的原始地址，此处简化为直接释放free_list）
    // 若需精准释放，可在控制块中增加raw_pool指针存储malloc的原始地址
    if (level->free_list != NULL) {
        free((void*)((size_t)level->free_list & ~(level->align - 1)));
    }
    free(level); // 释放控制块
}

kvs_l2_alloc_cb_t* kvs_l2_alloc_init(
    size_t init_chunk_size,  // 初始单块大小
    size_t step_size,        // 每级步长（必须2的幂）
    size_t max_level,        // 多级池总级别数（>0）
    size_t blk_num,          // 每级池的块数（>0）
    size_t align             // 对齐数（必须2的幂，且整除所有级的块大小）
) {
    if (// 基础非零校验
        init_chunk_size == 0 || step_size == 0 || max_level == 0 || blk_num == 0 || align == 0
        // 2的幂校验（step_size/align必须是2的幂，一级池要求）
        || !MP_IS_POW2(step_size) || !MP_IS_POW2(align)
        // 初始块大小对齐校验（一级池要求blk_size%align==0）
        || (init_chunk_size % align) != 0) {
        return NULL;
    }

    // printf("参数校验通过\n");
    kvs_l2_alloc_cb_t* l2_cb = (kvs_l2_alloc_cb_t*)malloc(sizeof(kvs_l2_alloc_cb_t));
    if (l2_cb == NULL) {
        return NULL;
    }
    // printf("分配成功通过\n");

    l2_cb->init_chunk_size = init_chunk_size;
    l2_cb->step_size = step_size;
    l2_cb->max_level = max_level;
    l2_cb->mempool_list = NULL; // 链表头初始化为NULL，后续赋值

    kvs_mempool_level_t *cur_level = NULL, *prev_level = NULL;
    size_t base = 1;
    for (size_t i = 0; i < max_level; i++) {
        // 计算当前级的单块大小：init * i * step
        size_t cur_blk_size = init_chunk_size * base;
        base *= step_size;
        
        // 额外校验：当前级块大小是否对齐（避免一级池初始化返回NULL）
        if (cur_blk_size % align != 0) {
            goto FAILED; // 跳转到错误处理，释放已分配资源
        }

        // 创建当前级的一级定长内存池
        cur_level = kvs_memory_pool_init(blk_num, cur_blk_size, align);
        // printf("初始化创建子池 blk_num = %d, blk_size = %d, align, 地址：%p\n", blk_num, cur_blk_size, align, cur_level->next_level);
        if (cur_level == NULL) {
            goto FAILED; // 跳转到错误处理
        }

        // 链接到多级池链表：处理第一个节点和后续节点
        if (prev_level == NULL) {
            // 第一个节点：赋值为链表头
            l2_cb->mempool_list = cur_level;
        } else {
            // 后续节点：上一级的next_level指向当前级
            prev_level->next_level = cur_level;
        }
        // 移动前驱指针，准备下一次循环
        prev_level = cur_level;
    }

    // 所有级别创建成功，返回二级控制块
    // printf("初始化通过%p\n", l2_cb);
    return l2_cb;

FAILED:
    // 释放已创建的所有一级池链表
    kvs_mempool_list_destroy(l2_cb->mempool_list);
    // 释放二级控制块
    free(l2_cb);
    // 返回NULL表示初始化失败
    printf("初始化失败\n");

    return NULL;
}

void kvs_mempool_list_destroy(kvs_mempool_level_t* head) {
    kvs_mempool_level_t* cur = head;
    while (cur != NULL) {
        kvs_mempool_level_t* next = cur->next_level;
        // 销毁单个一级池（需实现一级池的销毁逻辑，之前提供过简化版）
        kvs_mempool_destroy(cur);
        cur = next;
    }
}

void kvs_l2_alloc_destroy(kvs_l2_alloc_cb_t* l2_cb) {
    if (l2_cb == NULL) return;
    // 销毁所有一级池链表
    kvs_mempool_list_destroy(l2_cb->mempool_list);
    // 销毁二级控制块
    free(l2_cb);
}

void *kvs_l2_alloc_malloc(kvs_l2_alloc_cb_t* inst, size_t size) {
    // 参数校验
    if(inst && size == 0) {
        printf("inst = %p, size = %zu\n", inst, size);
        printf("内存池句柄未初始化或内存分配未定义行为\n");
        return NULL;
    }
    printf("a\n");
    // 匹配最优子池
    printf("句柄为 %p\n", inst);
    kvs_mempool_level_t* cur_level = inst->mempool_list;
    printf("t\n");
    while(cur_level) {
        if(cur_level->blk_size >= size) {
            printf("分配大小%zu\n", cur_level->blk_size);
            return kvs_mempool_alloc(cur_level);
        }
        cur_level = cur_level->next_level;
    }
    printf("b\n");
    return NULL;
}

void kvs_l2_alloc_free(kvs_l2_alloc_cb_t* inst,void* ptr) {
    // 参数校验
    if(!inst && !ptr) {
        return;
    }
    // 匹配最优子池
    kvs_mempool_level_t* cur_level = inst->mempool_list;
    int freed = 0;
    while(cur_level) {
        if(kvs_mempool_free(cur_level, ptr) == 0) {
            freed = 1;
            break;
        }
        cur_level = cur_level->next_level;
    }

    // 如果没有在任何子池中找到对应块，则认为该指针不是内存池分配的，使用 free 释放
    if (!freed) {
        free(ptr);
    }
}
void *kvs_malloc(size_t size) {
    printf("分配内存\n");
    void* ret = kvs_l2_alloc_malloc(global_mempool, size);
    printf("分配完成\n");
    if(ret) {
        return ret;
    }else {
        // 分配失败，直接分配
        return malloc(size);
    }
}

void kvs_free(void *ptr) {
    // printf("释放内存");
    kvs_l2_alloc_free(global_mempool, ptr);
}

// int main() {
//     printf("===== KV内存池测试开始 =====\n");

//     // 核心修复1：传入【合法参数】（x86_64下16字节对齐，所有级块数被16整除）
//     // 各级块大小：16、32、64、128（max_level=4，step_size=16，均为16的倍数）
//     global_mempool = KVS_L2_ALLOC_GET(16, 2, 4);
//     // 核心修复2：校验初始化结果，避免NULL解引用
//     if (global_mempool == NULL) {
//         fprintf(stderr, "测试失败：二级池初始化失败\n");
//         return -1;
//     }

//     printf("\n----- 开始分配内存 -----\n");
//     // 分配不同类型数据（调整为合法大小，匹配池大小）
//     char* buff = (char*)kvs_malloc(12);  // 匹配16字节池
//     if (buff) strcpy(buff, "plus ultra");

//     int* value = (int*)kvs_malloc(sizeof(int));  // 4字节→匹配16字节池
//     if (value) *value = 10;

//     long long* value_l = (long long*)kvs_malloc(sizeof(long long));  // 8字节→匹配16字节池
//     if (value_l) *value_l = (1LL << 23);  // 修复：1<<23加LL，避免整型溢出

//     float* value_f = (float*)kvs_malloc(sizeof(float));  // 4字节→匹配16字节池
//     if (value_f) *value_f = 3.14f;

//     printf("\n----- 打印数据 -----\n");
//     if (buff) printf("buff = %s\n", buff);
//     if (value) printf("value = %d\n", *value);
//     if (value_l) printf("value_l = %lld\n", *value_l);
//     if (value_f) printf("value_f = %f\n", *value_f);

//     printf("\n----- 开始释放内存 -----\n");
//     kvs_free(buff);
//     kvs_free(value);
//     kvs_free(value_l);
//     kvs_free(value_f);

//     printf("\n----- 销毁内存池 -----\n");
//     // 核心修复3：传入指针类型的全局池，匹配函数参数
//     kvs_l2_alloc_destroy(global_mempool);
//     global_mempool = NULL;

//     printf("\n===== KV内存池测试结束 =====\n");
//     return 0;
// }