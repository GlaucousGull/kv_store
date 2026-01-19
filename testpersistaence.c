#include "kvs_persistence_c.h"
#include "kvs_container_adapter.h"
#include <string.h>

void kv_printf(const char* key, const char* value, void* arg) {
    printf("key --> %s\t value --> %s\n", key, value);
}

int main() {
    // 使用本地容器实例，避免依赖全局符号
    kvs_container_t container;
    memset(&container, 0, sizeof(container));
    if (kvs_container_create(&container) != 0) {
        fprintf(stderr, "创建容器失败\n");
        return -1;
    }

    // 创建持久化实例
    KVPersistenceHandle handle = kv_persistence_create("./kvFullTest.txt");
    if (!handle) {
        fprintf(stderr, "创建持久化实例失败\n");
        kvs_container_destroy(&container);
        return -1;
    }

    // 打开文件
    if (kv_persistence_open_read(handle) != KV_SUCCESS) {
        fprintf(stderr, "打开文件失败\n");
        kv_persistence_destroy(handle);
        kvs_container_destroy(&container);
        return -1;
    }

    // 从文件加载KV到容器
    if (kv_persistence_load_to_container(handle, &container) != KV_SUCCESS) {
        fprintf(stderr, "加载KV到容器失败\n");
        kv_persistence_destroy(handle);
        kvs_container_destroy(&container);
        return -1;
    }

    kvs_container_foreach(&container, kv_printf, NULL);

    // 写入新 KV
    kvs_container_set(&container, "Teacher", "Darren");
    kvs_container_set(&container, "Student001", "ZhangSan");

    kvs_container_foreach(&container, kv_printf, NULL);

    // 从容器刷盘到文件
    if (kv_persistence_save_from_container(handle, &container) != KV_SUCCESS) {
        fprintf(stderr, "刷盘失败\n");
        kv_persistence_destroy(handle);
        kvs_container_destroy(&container);
        return -1;
    }

    // 释放资源
    kv_persistence_destroy(handle);
    kvs_container_destroy(&container);
    return 0;
}