#include "kvs_persistence_c.h"
#include "kvs_persistence.h"
#include "kvs_container_adapter.h"
#include <cstdio>
#include <string.h>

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
#ifdef __cplusplus
extern "C" {
#endif

KVPersistenceHandle kv_persistence_create(const char* filename) {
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
        p->close();
        delete p;
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
    }
}


// （注意：具体加载实现见下方）

// 全量持久化写入 KV 对方法
KVError kv_full_persistrence_write(KVPersistenceHandle handle, const char* key, const char* value) {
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
        // printf("刷盘函数\n");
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
KVError kv_persistence_open_write(KVPersistenceHandle handle) {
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
KVPersistenceHandle kv_Ipersistence_create(const char* filename) {
    if (filename == nullptr) return nullptr;
    std::string filename_t(filename);
    if (filename_t.empty()) return nullptr;
    try {
        return static_cast<void*>(new KVIncrPersistence(filename_t));
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
        return nullptr;
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
        return nullptr;
    }
}

// 销毁增量持久化操作句柄
void kv_Ipersistence_destroy(KVPersistenceHandle handle) {
    if(handle == nullptr) return;
    try {
        KVIncrPersistence* p = static_cast<KVIncrPersistence*>(handle);
        p->close();
        delete p;
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
    }
}

// 打开增量持久化文件
KVError kv_Ipersistence_open_write(KVPersistenceHandle handle) {
    if(handle == nullptr) return KV_ARGU_ERROR;
    try {
        KVIncrPersistence* p = static_cast<KVIncrPersistence*>(handle);
        if(p->openWriteStream()) return KV_SUCCESS;
        else return KV_OPEN_ERROR;
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
        return KV_EXCEPTION;
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
        return KV_EXCEPTION;
    }
}
KVError kv_Ipersistence_open_read(KVPersistenceHandle handle) {
    if(handle == nullptr) return KV_ARGU_ERROR;
    try {
        KVIncrPersistence* p = static_cast<KVIncrPersistence*>(handle);
        if(p->openReadStream()) return KV_SUCCESS;
        else return KV_OPEN_ERROR;
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
        return KV_EXCEPTION;
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
        return KV_EXCEPTION;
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
        return KV_EXCEPTION;
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
        return KV_EXCEPTION;
    }
}

// 指令转换函数

// 从增量文件中加载指令并且执行到容器（适配统一容器接口）
KVError kv_Ipersistence_load_to_container(KVPersistenceHandle handle, kvs_container_t *container) {
    if(handle == nullptr || container == nullptr) return KV_ARGU_ERROR;
    try {
        // 从文件加载指令到容器中，本质是执行指令
        // 所以需要操作容器的 增删查改 指令

        KVIncrPersistence* p = static_cast<KVIncrPersistence*>(handle);
        if(!p->isOpenRead()) {
            p->close();
            p->openReadStream();
        }
        if(!p->read([&](const std::string& cmd, const std::string& key, const std::string& value) {
            // 这里因为一次只能启用一个容器，如果上一次使用的是 array，用户修改启用的容器
            // 那么我们需要转换指令操作
            if(cmd.compare("SET") == 0
             ||cmd.compare("RSET") == 0
             ||cmd.compare("HSET") == 0
             ||cmd.compare("SSET") == 0) {
                // 调用写入容器接口
                kvs_container_set(container, (char*)key.c_str(), (char*)value.c_str());
                return KV_SUCCESS; // SET分支：有return
             }
            if(cmd.compare("MOD") == 0
             ||cmd.compare("RMOD") == 0
             ||cmd.compare("HMOD") == 0
             ||cmd.compare("SMOD") == 0) {
                // 调用修改容器接口
                kvs_container_mod(container, (char*)key.c_str(), (char*)value.c_str());
                return KV_SUCCESS; // MOD分支：有return
             }
            if(cmd.compare("DEL") == 0
             ||cmd.compare("RDEL") == 0
             ||cmd.compare("HDEL") == 0
             ||cmd.compare("SDEL") == 0) {
                // 调用删除容器接口
                kvs_container_del(container, (char*)key.c_str());
                return KV_SUCCESS; // 【修改1】DEL分支补充return
             }
            // 【修改2】兜底：未匹配的指令（如GET/EXIST）返回明确的错误码
            fprintf(stderr, "未识别的增量指令：%s，跳过执行\n", cmd.c_str());
            return KV_ARGU_ERROR; // 所有未匹配分支都有return
        })) {
            fprintf(stderr, "增量读取失败\n");
            return KV_READ_ERROR;
        }
        return KV_SUCCESS;
    } catch (std::exception& e) {
        fprintf(stderr, "C++异常 %s\n", e.what());
        return KV_EXCEPTION;
    } catch (...) {
        fprintf(stderr, "C++未知异常\n");
        return KV_EXCEPTION;
    }
}

//  将kv对追加写入增量文件
KVError kv_incr_persistrence_app(KVPersistenceHandle handle, const char* command, const char* key, const char* value) {
    if(handle == nullptr || command == nullptr || key == nullptr) {
        return KV_ARGU_ERROR;
    }
    const char* safe_value = (value && strlen(value)) ? value : "";
    // printf("进入增量追加文件\n");
    try {
        // printf("对象地址为：%p\n", handle);
        KVIncrPersistence* p = static_cast<KVIncrPersistence*>(handle);

        if(!p->isOpenWrite()) {
            p->close();
            p->openWriteStream();
        }
        // printf("写入中 key = %s   value = %s\n", key, safe_value);
        p->write(std::string(command), std::string(key), std::string(safe_value));
        return KV_SUCCESS;
    } catch (std::runtime_error& e) {
        fprintf(stderr, "写入失败 %s\n", e.what());
        return KV_WRITE_ERROR;
    } CATCH_EXCEPTION(KV_EXCEPTION)
}

#ifdef __cplusplus
}
#endif

