#ifndef __CONFIG_H__
#define __CONFIG_H__

#include <string>
#include <unordered_map>
#include <fstream>
#include <sstream>
#include <iostream>
#include <cstdlib>

// ============================================================
// 简单的 key=value 配置文件解析器
// 支持：# 开头的注释行、空行、key=value 格式
// ============================================================
class Config {
public:
    // 从文件加载配置
    bool load(const std::string& filePath) {
        std::ifstream file(filePath);
        if (!file.is_open()) {
            std::cerr << "[Config] 无法打开配置文件: " << filePath << std::endl;
            return false;
        }

        std::string line;
        int lineNo = 0;
        while (std::getline(file, line)) {
            lineNo++;

            // 去除行首行尾空白
            line = trim(line);

            // 跳过空行和注释行
            if (line.empty() || line[0] == '#') {
                continue;
            }

            // 查找 '='
            size_t pos = line.find('=');
            if (pos == std::string::npos) {
                std::cerr << "[Config] 第 " << lineNo << " 行格式错误（缺少 =）: " << line << std::endl;
                continue;
            }

            std::string key = trim(line.substr(0, pos));
            std::string value = trim(line.substr(pos + 1));

            if (key.empty()) {
                std::cerr << "[Config] 第 " << lineNo << " 行 key 为空" << std::endl;
                continue;
            }

            data_[key] = value;
        }

        file.close();
        std::cout << "[Config] 成功加载配置文件: " << filePath
            << "（" << data_.size() << " 项）" << std::endl;
        return true;
    }

    // 获取字符串值
    std::string getString(const std::string& key, const std::string& defaultValue = "") const {
        auto it = data_.find(key);
        if (it != data_.end()) {
            return it->second;
        }
        return defaultValue;
    }

    // 获取整数值
    int getInt(const std::string& key, int defaultValue = 0) const {
        auto it = data_.find(key);
        if (it != data_.end()) {
            return std::atoi(it->second.c_str());
        }
        return defaultValue;
    }

    // 检查某个 key 是否存在
    bool has(const std::string& key) const {
        return data_.find(key) != data_.end();
    }

private:
    std::unordered_map<std::string, std::string> data_;

    // 去除字符串首尾空白
    static std::string trim(const std::string& s) {
        size_t start = 0;
        while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r')) {
            start++;
        }
        size_t end = s.size();
        while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r')) {
            end--;
        }
        return s.substr(start, end - start);
    }
};

#endif


