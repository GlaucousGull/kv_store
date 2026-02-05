#include "kvs_persistence.h"
#include <sstream>

// ===================== 抽象基类实现 =====================
// 构造函数实现
KVPersistence::KVPersistence(const std::string& filename)
    :m_filename(filename)
    ,m_isReadable(false)
    ,m_isWritable(false)
    {
        // 初始化时就自动检查文件是否存在，如果不存在自动创建相应的文件
        m_ofs.open(m_filename, std::ios::app);
        m_ofs.close();
    }

// 析构函数实现
KVPersistence::~KVPersistence() {
    close(); // 调用close确保流关闭
}

// 打开文件写入流
bool KVPersistence::openWriteStream() {
    m_ofs.open(m_filename, std::ios::out);
    if(!m_ofs.is_open()) {
        throw std::runtime_error("写文件打开失败: " + m_filename);
    }
    m_isReadable = false;
    m_isWritable = true;
    return true;
}

// 打开文件读取流
bool KVPersistence::openReadStream() {
    m_ifs.open(m_filename, std::ios::in);
    if(!m_ifs.is_open()) {
        throw std::runtime_error("读文件打开失败：" + m_filename);
    }
    m_isReadable = true;
    m_isWritable = false;
    return true;
}



// close方法实现
void KVPersistence::close() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_ofs.is_open()) {
        m_ofs.flush();
        m_ofs.close();
    }
    if (m_ifs.is_open()) {
        m_ifs.close();
    }
    m_isWritable = false;
    m_isReadable = false;
}

// 
bool KVPersistence::isOpenWrite() const {
    return m_isWritable;
}
bool KVPersistence::isOpenRead() const {
    return m_isReadable;
}

// 转义特殊字符实现
std::string KVPersistence::escapeSpecialChars(const std::string& str) {
    std::string res;
    for (char c : str) {
        if (c == ':' || c == '\n' || c == '\\') {
            res += '\\';
        }
        res += c;
    }
    return res;
}

// 还原特殊字符实现
std::string KVPersistence::unescapeSpecialChars(const std::string& str) {
    std::string res;
    bool is_escape = false;
    for (char c : str) {
        if (is_escape) {
            res += c;
            is_escape = false;
        } else if (c == '\\') {
            is_escape = true;
        } else {
            res += c;
        }
    }
    return res;
}

// 检查写模式实现
void KVPersistence::checkWriteable() {
    if (!m_isWritable || !m_ofs.good()) {
        throw std::logic_error("未开启写模式，无法写入！");
    }
}

// 检查读模式实现
void KVPersistence::checkReadable() {
    if (!m_isReadable || !m_ifs.good()) {
        throw std::logic_error("未开启读模式，无法读取！");
    }
}

// ===================== 全量模式子类实现 =====================
// open方法实现
bool KVFullPersistence::openWriteStream() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if(m_isWritable) return true;

    m_ofs.open(m_filename, std::ios::out | std::ios::trunc);
    if (!m_ofs.is_open()) {
        throw std::runtime_error("全量模式打开文件失败：" + m_filename);
    }
    m_isWritable = true;
    m_isReadable = false;
    return true;
}

// 全量写
bool KVFullPersistence::write(const std::string& key, const std::string& value, const std::string& unused) {
    return write(key, value);
}

// 全量写
bool KVFullPersistence::write(const std::string& key, const std::string& value) {
    std::lock_guard<std::mutex> lock(m_mutex);
    checkWriteable();

    std::string key_esc = escapeSpecialChars(key);
    std::string value_esc = escapeSpecialChars(value);

    m_ofs << key_esc << ":" << value_esc << std::endl;
    // std::cout << "写入成功，写入写文件" << m_filename << "  key: " << key_esc << "  value: " << value_esc << std::endl;

    if(m_ofs.fail()) {
        throw std::runtime_error("全量模式写入KV失败:" + key);
    }
    return true;
}


// 全量读
bool KVFullPersistence::read(std::function<void(const std::string&, const std::string&, const std::string&)> callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    checkReadable();

    std::string line;
    size_t count = 0;
    while (std::getline(m_ifs, line)) {
        count++;
        if (line.empty() || line[0] == '#') continue;
        size_t sep_pos = line.find(':');
        if (sep_pos == std::string::npos) {
            std::cerr << "全量模式：行格式错误" << count << "，跳过：" << line << std::endl;
            continue;
        }
        std::string key = unescapeSpecialChars(line.substr(0, sep_pos));
        std::string value = unescapeSpecialChars(line.substr(sep_pos + 1));
        callback(key, value, "");
    }
    return true;
}

// openForRead私有方法实现
bool KVFullPersistence::openReadStream() {
    if (m_isReadable) return true;
    m_ifs.open(m_filename, std::ios::in);
    if (!m_ifs.is_open()) {
        throw std::runtime_error("全量模式打开读文件失败：" + m_filename);
    }
    m_isReadable = true;
    m_isWritable = false;
    return true;
}

// ===================== 增量模式子类实现 =====================
// open方法实现
bool KVIncrPersistence::openWriteStream() {
    std::lock_guard<std::mutex> lock(m_mutex);

    if(m_isWritable) return true;
    m_ofs.open(m_filename, std::ios::out | std::ios::app);
    if (!m_ofs.is_open()) {
        throw std::runtime_error("增量模式打开文件失败：" + m_filename);
    }
    m_isWritable = true;
    m_isReadable = false;
    return true;
}

// 增量写
bool KVIncrPersistence::write(const std::string& command, const std::string& key, const std::string& value) {
    std::lock_guard<std::mutex> lock(m_mutex);
    checkWriteable();

    std::string cmd_esc = escapeSpecialChars(command);
    std::string key_esc = escapeSpecialChars(key);
    std::string val_esc = escapeSpecialChars(value);
    if(m_filename == "") {
        std::cout << "地址为空" << std::endl;
    }
    // 拼接增量指令
    std::string line = cmd_esc + ":" + key_esc + ":" + val_esc;
    m_ofs << line << std::endl;

    if (m_ofs.fail()) {
        throw std::runtime_error("增量模式写入指令失败：" + command + ":" + key + value);
    }
    return true;
}

// 增量读
bool KVIncrPersistence::read(std::function<void(const std::string&, const std::string&, const std::string&)> callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    checkReadable();

    std::string line;
    size_t count = 0;
    while (std::getline(m_ifs, line)) {
        count++;
        // 跳过空行/注释行
        if (line.empty() || line[0] == '#') continue;

        size_t first_sep = line.find(':');
        // 至少要有一个冒号（cmd:key 或 cmd:key:value）
        if (first_sep == std::string::npos) {
            std::cerr << "增量模式：行格式错误（无冒号），行号" << count << "，跳过：" << line << std::endl;
            continue;
        }

        // 提取cmd（不能为空）
        std::string cmd = unescapeSpecialChars(line.substr(0, first_sep));
        if (cmd.empty()) {
            std::cerr << "增量模式：指令为空，行号" << count << "，跳过：" << line << std::endl;
            continue;
        }

        // 找第二个冒号（允许不存在，此时value为空）
        size_t second_sep = line.find(':', first_sep + 1);
        std::string key, value;

        if (second_sep == std::string::npos) {
            // 只有一个冒号：cmd:key（如EXIST:key）
            key = unescapeSpecialChars(line.substr(first_sep + 1));
            value = ""; // 无value
        } else {
            // 有两个冒号：cmd:key:value（包括value为空的情况，如DEL:key:）
            key = unescapeSpecialChars(line.substr(first_sep + 1, second_sep - first_sep - 1));
            value = unescapeSpecialChars(line.substr(second_sep + 1));
        }

        // 传递有效数据到回调
        callback(cmd, key, value);
    }
    return true;
}

// appendCom特有方法实现
bool KVIncrPersistence::appendCom(const std::string& command, const std::string& key, const std::string& value) {
    return write(command, key, value);
}


bool KVIncrPersistence::openReadStream() {
    if (m_isReadable) return true;
    m_ifs.open(m_filename, std::ios::in);
    if (!m_ifs.is_open()) {
        throw std::runtime_error("增量模式打开读文件失败：" + m_filename);
    }
    m_isReadable = true;
    m_isWritable = false;
    return true;
}

// // 全量模式写测试
// void testFull() {
//     std::string filename = "kvFullTest.txt";
//     KVFullPersistence clKV(filename);
//     clKV.open();
//     // 写入
//     clKV.write("people", "shi");
//     clKV.write("people", "chenajiao");
//     clKV.write("people", "lisi");
//     clKV.write("people", "zhangsan");
//     std::cout << "全量模式写入测试完成" << std::endl;
//     clKV.close();
// }

// // 增量模式写测试
// void testIncr() {
//     std::string filename = "kvIncrTest.txt";
//     KVIncrPersistence clKV(filename);
//     // 打开文件
//     clKV.open();
//     // 写入
//     clKV.appendCom("SET", "people", "shi");
//     clKV.appendCom("SET", "people", "chenajiao");
//     clKV.appendCom("SET", "people", "lisi");
//     clKV.appendCom("SET", "people", "zhangsan");
//     std::cout << "增量模式写入测试完成" << std::endl;
//     clKV.close();
// }

// // 全量模式读测试
// void testFull(int val) {
//     std::string filename = "kvFullTest.txt";
//     KVFullPersistence clKV(filename);
//     clKV.read([](const std::string& key, const std::string& value, const std::string& used) {
//         std::cout << "key --> " << key << "\t" << "value --> " << value << std::endl;
//     });
//     clKV.close();
// }

// // 增量模式读测试
// // 全量模式读测试
// void testIncr(int val) {
//     std::string filename = "kvIncrTest.txt";
//     KVIncrPersistence clKV(filename);
//     clKV.read([](const std::string& com, const std::string& key, const std::string& value) {
//         std::cout << "command -- >" << com << "\t" << "key --> " << key << "\t" << "value --> " << value << std::endl;
//     });
//     clKV.close();
// }

// int main(int argc, char** argv) {
//     // 测试
//     // testIncr();
//     // testFull();

//     testFull(1);
//     testIncr(1);
//     return 0;
// }