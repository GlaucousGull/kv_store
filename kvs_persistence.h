#ifndef KVS_PERSISTENCE_H
#define KVS_PERSISTENCE_H

#include <iostream>
#include <fstream>
#include <string>
#include <functional>
#include <mutex>
#include <stdexcept>

class KVPersistence {
public:
    // 构造/析构声明
    explicit KVPersistence(const std::string& filename);
    virtual ~KVPersistence();

    // 禁止拷贝
    KVPersistence(const KVPersistence&) = delete;
    KVPersistence& operator=(const KVPersistence&) = delete;

    // 纯虚函数声明（强制子类实现）

    // 打开文件写入流
    bool openWriteStream();
    // 打开文件读取流
    virtual bool openReadStream();
    // 写入文件流
    virtual bool write(const std::string& arg1, const std::string& arg2, const std::string& arg3) = 0;
    // 读取文件流
    virtual bool read(std::function<void(const std::string&, const std::string&, const std::string&)> callback) = 0;

    // 通用方法声明
    void close();
    bool isOpenWrite() const;
    bool isOpenRead() const;

protected:
    // 成员变量声明（protected，子类可访问）
    std::string m_filename;
    std::ofstream m_ofs;
    std::ifstream m_ifs;
    bool m_isReadable = false;
    bool m_isWritable = false;
    std::mutex m_mutex;

    // 转义方法
    std::string escapeSpecialChars(const std::string& str);
    // 反转义方法
    std::string unescapeSpecialChars(const std::string& str);
    // 检测写状态
    void checkWriteable();
    // 检测读状态
    void checkReadable();
};

// ===================== 全量模式子类声明 =====================
class KVFullPersistence : public KVPersistence {
public:
    // 继承父类构造函数
    using KVPersistence::KVPersistence;

    // 纯虚函数实现声明
    bool openWriteStream();
    bool openReadStream() override;
    // 重写方法
    bool write(const std::string& key, const std::string& value, const std::string& unused) override;
    // 隐藏父类方法
    bool write(const std::string& key, const std::string& value);
    bool read(std::function<void(const std::string&, const std::string&, const std::string&)> callback) override;

    // 全量模式特有方法声明
    template <typename KVStorage>
    bool saveAll(KVStorage& storage) {
        if (!isOpenWrite() || !m_isWritable) {
            throw std::logic_error("全量刷盘失败：未打开写模式");
        }
        // 写注释头
        write("# KV Persistence File (auto-generated)", "");
        // 遍历存储写入
        storage.foreach([this](const std::string& key, const std::string& value) {
            this->write(key, value);
        });
        return true;
    }
};

// ===================== 增量模式子类声明 =====================
class KVIncrPersistence : public KVPersistence {
public:
    // 继承父类构造函数
    using KVPersistence::KVPersistence;

    // 纯虚函数实现声明
    bool openWriteStream();
    bool openReadStream() override;
    bool write(const std::string& command, const std::string& key, const std::string& value) override;
    bool read(std::function<void(const std::string&, const std::string&, const std::string&)> callback) override;

    // 增量模式特有方法声明
    bool appendCom(const std::string& command, const std::string& key, const std::string& value);

    std::string getFilename() { return m_filename; }
};

#endif // KV_PERSISTENCE_H