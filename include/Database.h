#pragma once
#include <sqlite3.h>
#include <string>
#include <mutex>

// 用户表的 SQLite 封装
// SQLite 连接不是线程安全的，所有查询用一把互斥锁串行化
// 含 mutex 成员，拷贝构造被隐式删除
class Database {
public:
    // 打开数据库并建表
    // db_path 是文件路径，相对路径按进程工作目录解析，文件不存在时自动创建
    Database(const std::string& db_path);

    // 关闭数据库连接
    ~Database();

    // 注册用户，用户名已存在时返回 false
    bool registerUser(const std::string& username, const std::string& password);

    // 登录，用户不存在或密码错误都返回 false，不区分原因
    bool loginUser(const std::string& username, const std::string& password);

private:
    sqlite3* db_;
    std::mutex db_mutex_;  // 保护整个对象，锁粒度较粗
};
