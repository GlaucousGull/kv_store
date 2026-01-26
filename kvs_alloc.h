#ifndef __KVS_ALLOC_H__
#define __KVS_ALLOC_H__
#include <stdlib.h>
#include <unistd.h>

// 内存池设计方案：
// 由于需要兼容不同引擎层的容器
// 数组需要在一开始就分配大块内存池，后续数组元素也需要分配不大于128字节的内存块，释放kv对也是需要释放相应的128字节的内存块
// 红黑树的节点是在 增加时分配内存块，删除时释放，这个没什么规律
// 哈希表与数组一致，一开始需要分配大内存块
// 跳跃表与数组也是一致的
// 所以只考虑 数组和红黑树

// 实现方案：
// 程序开始时分配超大内存块
// 内部划分 多个子池
// 分为16B子池/32B子池/64B子池/128B子池
// 一个数组存池子池指针
// 子池内部需要维护一张表，表用单链表节点来实现

// 内存池需要字节对齐
// 内存池的字节对齐是内存池在

#include <stdlib.h>
#include <stddef.h> // 包含size_t定义

// 内存向上对齐（数值）
#define mp_align(n, alignment) (((n)+(alignment-1)) & ~(alignment-1))
// 内存向上对齐（指针）
#define mp_align_ptr(p, alignment) (void *)((((size_t)p)+(alignment-1)) & ~(alignment-1))
// 判断是否为2的整数次幂
#define MP_IS_POW2(x) ((x) && ((x) & (x - 1)) == 0)
// 地址向下对齐（核心用于对齐校验）
#define mp_align_ptr_down(p, alignment) (void *)(((size_t)p) & ~(alignment-1))


// 内存池默认块数（优化命名：移除双下划线，符合C标准+项目kvs前缀规范）
#define KVS_BLK_NUM (1 << 16)

// 二级内存池架构自适应初始化宏（核心逻辑不变，优化兼容性+安全性+可读性）
#if defined(__x86_64__) || defined(_M_X64)  // 兼容GCC/Clang + MSVC编译器的x86_64架构
    #define KVS_L2_ALLOC_GET(init_size, step_size, max_level) \
        kvs_l2_alloc_init( (init_size), (step_size), (max_level), KVS_BLK_NUM, 16 )
#elif defined(__i386__) || defined(_M_IX86) // 兼容GCC/Clang + MSVC编译器的i386架构
    #define KVS_L2_ALLOC_GET(init_size, step_size, max_level) \
        kvs_l2_alloc_init( (init_size), (step_size), (max_level), KVS_BLK_NUM, 8 )
#else  // 非x86架构兜底：编译报错并提示不支持，避免隐式错误
    #error "KVS L2 Mempool only support x86_64/i386 architecture now!"
#endif




// 一级分配结构体
typedef struct kvs_mempool_level_s {
    size_t blk_size;            // 本级别池的单个内存块大小
    size_t pool_total_blk;      // 本级别池的总块数
    size_t pool_free_blk;       // 本级别池的空闲块数
    size_t pool_used_blk;       // 本级别池的已用块数
    void* pool_start_ptr;       // 本级别池的内存起始地址
    void* free_list;            // 本级别池的空闲块头指针
    struct kvs_mempool_level_s* next_level; // 多级池的下一级别池指针（修正拼写）
    size_t align;               // 本级别池的内存对齐参数
} kvs_mempool_level_t;

// 内存池初始化
// 参数1: 总块数  参数2：单个块大小  参数3：内存对齐数（必须是2的幂次）
// 返回：内存池级别控制块指针，失败返回NULL
kvs_mempool_level_t* kvs_memory_pool_init(size_t num_blk, size_t size_blk, size_t align);

// 内存池单个块分配接口
void* kvs_mempool_alloc(kvs_mempool_level_t* level);
// 内存池单个块释放接口
int kvs_mempool_free(kvs_mempool_level_t* level, void* blk);

// 内存池整体销毁接口
void kvs_mempool_destroy(kvs_mempool_level_t* level);

// 二级分配需要

// 二级分配结构体
typedef struct kvs_l2_alloc_cb_s {
    size_t init_chunk_size;
    size_t max_level;
    size_t step_size;
    kvs_mempool_level_t* mempool_list;
} kvs_l2_alloc_cb_t;

// 销毁内存池
void kvs_mempool_list_destroy(kvs_mempool_level_t* head);

// 内存池初始化
kvs_l2_alloc_cb_t* kvs_l2_alloc_init(
    size_t init_chunk_size,  // 初始单块大小
    size_t step_size,        // 每级步长（必须2的幂）
    size_t max_level,        // 多级池总级别数（>0）
    size_t blk_num,          // 每级池的块数（>0）
    size_t align             // 对齐数（必须2的幂，且整除所有级的块大小）
);

/* NOTE: global_mempool should be defined in one C file. To avoid multiple
    definition errors when this header is included in multiple translation
    units, declare it as extern here and define it in kvs_alloc.c. */
extern kvs_l2_alloc_cb_t* global_mempool;

// 销毁内存池
void kvs_l2_alloc_destroy(kvs_l2_alloc_cb_t* l2_cb);

// 内存分配
void *kvs_malloc(size_t size);

// 内存释放
void kvs_free(void *ptr);

void *kvs_l2_alloc_malloc(kvs_l2_alloc_cb_t* inst, size_t size);
void kvs_l2_alloc_free(kvs_l2_alloc_cb_t* inst,void* ptr);

void *kvs_malloc(size_t size);
void kvs_free(void *ptr);

#endif