#include "kvs_persistence_c.h"
#include "kvs_persistence.h"
#include "kvs_container_adapter.h"
#include <cstdio>

// 捕获c++异常并进行处理
#define CATCH_EXCEPTION(error_code)     \
    catch (std::exception& e) {         \
        fprintf(stderr, "C++异常%s\n", e.what()); \
        return error_code;              \
    }                                   \
    catch (...) {                        \
        fprintf(stderr, "C++未知异常\n");   \
        return error_code;              \
    }

// 全量持久化的实例化方法
extern "C" KVPersistenceHandle kv_persistence_create(const char* filename) {
    if (filename == nullptr) return nullptr;
    std::string filename_t(filename);
    if (filename_t.empty()) return nullptr;
    try {
        return new KVFullPersistence(filename_t);
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
        return nullptr;
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
        return nullptr;
    }
}

// 释放全量持久化的方法
void kv_persistence_destroy(KVPersistenceHandle handle) {
    if (handle == nullptr) return;
    try {
        KVFullPersistence* p = static_cast<KVFullPersistence*>(handle);
        delete p;
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
    }
}


// （注意：具体加载实现见下方）

// 全量持久化写入 KV 对方法
KVError kv_full_persistrence_wirte(KVPersistenceHandle handle, const char* key, const char* value) {
    if(handle == nullptr || key == nullptr || value == nullptr) {
        return KV_ARGU_ERROR;
    }
    try {
        KVFullPersistence* p = static_cast<KVFullPersistence*>(handle);
        if(!p->isOpenWrite()) {
            p->close();
            p->openWriteStream();
        }
        p->write(std::string(key), std::string(value));
        return KV_SUCCESS;
    } catch (std::runtime_error& e) {
        fprintf(stderr, "写入失败 %s\n", e.what());
        return KV_WRITE_ERROR;
    } CATCH_EXCEPTION(KV_EXCEPTION)
}

KVError kv_persistence_load_to_container(KVPersistenceHandle handle, kvs_container_t *container) {
    if (handle == nullptr || container == nullptr) {
        return KV_ARGU_ERROR;
    }
    try {
        KVFullPersistence* p = static_cast<KVFullPersistence*>(handle);
        if(!p->isOpenRead()) {
            p->close();
            p->openReadStream();
        }
        p->read([&](const std::string& key, const std::string& value, const std::string&) {
            kvs_container_set(container, (char*)key.c_str(), (char*)value.c_str());
        });
        return KV_SUCCESS;
    } catch (std::runtime_error& e) {
        fprintf(stderr, "读取失败 %s\n", e.what());
        return KV_READ_ERROR;
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
        return KV_EXCEPTION;
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
        return KV_EXCEPTION;
    }
}

// 全量刷盘方法，将容器数据同步到文件中
KVError kv_persistence_save_from_container(KVPersistenceHandle handle, kvs_container_t *container) {
    if (handle == nullptr || container == nullptr) {
        return KV_ARGU_ERROR;
    }
    try {
        KVFullPersistence* p_full = static_cast<KVFullPersistence*>(handle);
        if(!p_full->isOpenWrite()) {
            p_full->openWriteStream();
        }
        kvs_container_foreach(container, [](const char* key, const char* value, void* arg) {
            KVFullPersistence* p = static_cast<KVFullPersistence*>(arg);
            p->write(std::string(key), std::string(value));
        }, handle);
        return KV_SUCCESS;
    } catch (std::runtime_error& e) {
        fprintf(stderr, "刷盘失败 %s\n", e.what());
        return KV_WRITE_ERROR;
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
        return KV_EXCEPTION;
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
        return KV_EXCEPTION;
    }
}

// 打开持久化文件（C 接口包装）
KVError kv_persistence_open_wirte(KVPersistenceHandle handle) {
    if (handle == nullptr) return KV_ARGU_ERROR;
    try {
        KVFullPersistence* p = static_cast<KVFullPersistence*>(handle);
        if (p->openWriteStream()) return KV_SUCCESS;
        return KV_OPEN_ERROR;
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
        return KV_EXCEPTION;
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
        return KV_EXCEPTION;
    }
}

KVError kv_persistence_open_read(KVPersistenceHandle handle) {
    if (handle == nullptr) return KV_ARGU_ERROR;
    try {
        KVFullPersistence* p = static_cast<KVFullPersistence*>(handle);
        if (p->openReadStream()) return KV_SUCCESS;
        return KV_OPEN_ERROR;
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
        return KV_EXCEPTION;
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
        return KV_EXCEPTION;
    }
}

KVError kv_persistence_close(KVPersistenceHandle handle) {
    if(handle == nullptr) return KV_ARGU_ERROR;
    try {
        KVFullPersistence* p = static_cast<KVFullPersistence*>(handle);
        if(!p->isOpenRead() && !p->isOpenWrite()) return KV_SUCCESS;
        p->close();
        return KV_SUCCESS;
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
        return KV_EXCEPTION;
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
        return KV_EXCEPTION;
    }
}

// 创建增量持久化操作句柄实例
extern "C" KVPersistenceHandle kv_Ipersistence_create(const char* filename) {
    if(filename == nullptr) {
        throw nullptr;
    }
    std::string filename_t(filename);
    if(filename_t.empty()) {
        return nullptr;
    }
    try {
        // 实例化句柄指针
        return new KVIncrPersistence(filename_t);
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
    }
}

// 销毁增量持久化操作句柄
void kv_Ipersistence_destroy(KVPersistenceHandle handle) {
    if(handle == nullptr) return;
    try {
        KVIncrPersistence* p = static_cast<KVIncrPersistence*>(handle);
        delete p;
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
    }
}

// 打开增量持久化文件
KVError kv_Ipersistence_open_wirte(KVPersistenceHandle handle) {
    if(handle == nullptr) return KV_ARGU_ERROR;
    try {
        KVIncrPersistence* p = static_cast<KVIncrPersistence*>(handle);
        if(p->openWriteStream()) return KV_SUCCESS;
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
    }
}
KVError kv_Ipersistence_open_read(KVPersistenceHandle handle) {
    if(handle == nullptr) return KV_ARGU_ERROR;
    try {
        KVIncrPersistence* p = static_cast<KVIncrPersistence*>(handle);
        if(p->openReadStream()) return KV_SUCCESS;
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
    }
}

// 关闭文件
KVError kv_Ipersistence_close(KVPersistenceHandle handle) {
    if(handle == nullptr) return KV_ARGU_ERROR;
    try {
        KVIncrPersistence* p = static_cast<KVIncrPersistence*>(handle);
        if(!p->isOpenRead() && !p->isOpenWrite()) return KV_SUCCESS;
        p->close();
        return KV_SUCCESS;
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
    }
}

// 从增量文件中加载KV到容器（适配统一容器接口）
KVError kv_Ipersistence_load_to_container(KVPersistenceHandle handle, kvs_container_t *container) {
    if(handle == nullptr || container == nullptr) return KV_ARGU_ERROR;
    try {
        // 从文件加载指令到容器中，本质是执行指令
        // 所以需要操作容器的 增删查改 指令

        KVIncrPersistence* p = static_cast<KVIncrPersistence*>(handle);
        if(p->isOpenRead()) {
            p->close();
            p->openReadStream();
        }
        p->read([&](const std::string& cmd, const std::string& key, const std::string& value) {
            // 这里因为一次只能启用一个容器，如果上一次使用的是 array，用户修改启用程序
            // 那么我们需要转换指令操作
        });
    }
}

//  将kv对追加写入增量文件
KVError kv_Ifull_persistrence_app(KVPersistenceHandle handle, const char* command, const char* key, const char* value) {
    if(handle == nullptr || key == nullptr || value == nullptr) {
        return KV_ARGU_ERROR;
    }
    try {
        KVIncrPersistence* p = static_cast<KVIncrPersistence*>(handle);
        if(!p->isOpenWrite()) {
            p->close();
            p->openWriteStream();
        }
        p->write(std::string(command), std::string(key), std::string(value));
        return KV_SUCCESS;
    } catch (std::runtime_error& e) {
        fprintf(stderr, "写入失败 %s\n", e.what());
        return KV_WRITE_ERROR;
    } CATCH_EXCEPTION(KV_EXCEPTION)
}

// 从容器刷盘到增量文件（适配统一容器的接口）
KVError kv_Ipersistence_save_from_container(KVPersistenceHandle handle, kvs_container_t *container) {
    
}
