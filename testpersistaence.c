#include "kvs_persistence_c.h"
#include "kvs_container_adapter.h"
#include <string.h>

void kv_printf(const char* key, const char* value, void* arg) {
    printf("key --> %s\t value --> %s\n", key, value);
}

int test_full() {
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

void test_incr() {
    // 创建容器句柄
    kvs_container_t container;
    memset(&container, 0, sizeof(container));
    kvs_container_create(&container);
    KVPersistenceHandle handle = kv_Ipersistence_create("./kvIncrTest.txt");

    kv_Ipersistence_load_to_container(handle, &container);

    kvs_container_foreach(&container, kv_printf, NULL);

    kv_Ipersistence_open_write(handle);
    
    kv_incr_persistrence_app(handle, "SET", "chenajiao1", "21");
    kv_incr_persistrence_app(handle, "SET", "chenajiao2", "22");
    kv_incr_persistrence_app(handle, "SET", "chenajiao3", "23");
    kv_incr_persistrence_app(handle, "SET", "chenajiao4", "24");

    kv_persistence_close(handle);
    
    kvs_container_destroy(&container);
    kv_persistence_destroy(handle);
}

int main() {
    test_incr();
    return 0;
}