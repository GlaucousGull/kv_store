#ifndef __KVS_PERSISTENCCE_C_H__
#define __KVS_PERSISTENCCE_C_H__

#include "kvs_container_adapter.h"

// 兼容层
#ifdef __cplusplus
extern "C" {
#endif

// C风格的错误码
typedef enum {
    KV_SUCCESS = 0,        // 成功
    KV_CREATE_ERROR = 1,    // 实例化失败
    KV_OPEN_ERROR = 2,      // 文件打开失败
    KV_WRITE_ERROR = 3,     // 写失败
    KV_READ_ERROR = 4,      // 读失败
    KV_ARGU_ERROR = 5,      // 参数异常
    KV_EXCEPTION = 6        // cpp本身代码抛出的异常
}KVError;

// kv 持久化操作句柄
typedef void* KVPersistenceHandle;

// 全量持久化操作集合

// 创建持久化实例
KVPersistenceHandle kv_persistence_create(const char* filename);

// 销毁持久化实例
void kv_persistence_destroy(KVPersistenceHandle handle);

// 打开持久化文件
KVError kv_persistence_open_wirte(KVPersistenceHandle handle);
KVError kv_persistence_open_read(KVPersistenceHandle handle);

// 关闭文件
KVError kv_persistence_close(KVPersistenceHandle handle);
// 从文件加载KV到容器（适配统一容器接口）
KVError kv_persistence_load_to_container(KVPersistenceHandle handle, kvs_container_t *container);

//  将kv对写入文件
KVError kv_full_persistrence_wirte(KVPersistenceHandle handle, const char* key, const char* value);

// 从容器刷盘到文件（适配统一容器的接口）
KVError kv_persistence_save_from_container(KVPersistenceHandle handle, kvs_container_t *container);


// 增量持久化操作集合

// 创建增量持久化操作句柄实例
KVPersistenceHandle kv_Ipersistence_create(const char* filename);

// 销毁增量持久化操作句柄
void kv_Ipersistence_destroy(KVPersistenceHandle handle);

// 打开增量持久化文件
KVError kv_Ipersistence_open_wirte(KVPersistenceHandle handle);
KVError kv_Ipersistence_open_read(KVPersistenceHandle handle);

// 关闭文件
KVError kv_Ipersistence_close(KVPersistenceHandle handle);

// 从增量文件中加载KV到容器（适配统一容器接口）
KVError kv_Ipersistence_load_to_container(KVPersistenceHandle handle, kvs_container_t *container);

//  将kv对追加写入增量文件
KVError kv_Ifull_persistrence_app(KVPersistenceHandle handle, const char* command, const char* key, const char* value);

// 从容器刷盘到增量文件（适配统一容器的接口）
KVError kv_Ipersistence_save_from_container(KVPersistenceHandle handle, kvs_container_t *container);

#ifdef __cplusplus
}
#endif

#endif