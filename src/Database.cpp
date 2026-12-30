#include "Database.h"

#include <stdexcept>   // 运行时异常
#include <string>

#include "Logger.h"

Database::Database(const std::string& db_path) {
    if (sqlite3_open(db_path.c_str(), &db_) != SQLITE_OK) {
        throw std::runtime_error("Failed to open database");
    }

    const char* sql = "CREATE TABLE IF NOT EXISTS users (username TEXT PRIMARY KEY, password TEXT);";
    char* errmsg = nullptr;

    if (sqlite3_exec(db_, sql, 0, 0, &errmsg) != SQLITE_OK) {
        // errmsg 由 SQLite 分配，要先拷进 std::string 再释放
        const std::string message = (errmsg != nullptr ? errmsg : "unknown error");
        sqlite3_free(errmsg);
        throw std::runtime_error("Failed to create table: " + message);
    }
}

Database::~Database() {
    // 有未 finalize 的语句时 sqlite3_close 返回 SQLITE_BUSY 且不关闭连接
    // 析构不能抛异常，失败时只能记日志
    const int rc = sqlite3_close(db_);
    if (rc != SQLITE_OK) {
        LOG_ERROR("Failed to close database: %s", sqlite3_errmsg(db_));
    }
}

bool Database::registerUser(const std::string& username, const std::string& password) {
    std::lock_guard<std::mutex> guard(db_mutex_);
    std::string sql = "INSERT INTO users (username, password) VALUES (?, ?);";
    sqlite3_stmt* stmt;

    // 用 ? 占位符而不是拼字符串，参数走绑定通道，引号无法破坏 SQL 结构
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        LOG_INFO("Failed to prepare registration SQL for user: %s" , username.c_str());
        return false;
    }

    // 绑定两个占位符，下标从 1 开始
    // SQLITE_TRANSIENT 让 SQLite 立即复制数据，调用方不用管理生命周期
    sqlite3_bind_text(stmt, 1, username.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, password.c_str(), -1, SQLITE_TRANSIENT);

    // 主键冲突和其他错误都走失败分支，不区分原因
    if (sqlite3_step(stmt) != SQLITE_DONE) {
        LOG_INFO("Registration failed for user: %s " , username.c_str());
        sqlite3_finalize(stmt);
        return false;
    }

    // 释放编译好的语句，否则泄漏
    sqlite3_finalize(stmt);
    LOG_INFO("User registered: %s" , username.c_str());
    return true;
}

bool Database::loginUser(const std::string& username, const std::string& password) {
    std::lock_guard<std::mutex> guard(db_mutex_);
    std::string sql = "SELECT password FROM users WHERE username = ?;";
    sqlite3_stmt* stmt;

    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        LOG_INFO("Failed to prepare login SQL for user: %s" , username.c_str());
        return false;
    }

    // 只绑定用户名，密码在 C++ 侧比较
    sqlite3_bind_text(stmt, 1, username.c_str(), -1, SQLITE_TRANSIENT);

    // 没有数据行时，查询错误和用户不存在都按失败处理
    if (sqlite3_step(stmt) != SQLITE_ROW) {
        LOG_INFO("User not found: %s" , username.c_str());
        sqlite3_finalize(stmt);
        return false;
    }

    // 读取密码列，先判空再构造 string，避免把空指针传给 std::string
    const unsigned char* stored_password = sqlite3_column_text(stmt, 0);
    if (stored_password == nullptr) {
        sqlite3_finalize(stmt);
        LOG_INFO("Login failed for user: %s" , username.c_str());
        return false;
    }
    // 按字节长度构造，值里含 \0 也不会被截断
    std::string password_str(
        reinterpret_cast<const char*>(stored_password),
        static_cast<std::size_t>(sqlite3_column_bytes(stmt, 0)));

    sqlite3_finalize(stmt);

    // 密码明文比较，没有哈希
    if (password != password_str) {
        // 日志只记录用户名，不记录密码或哈希值
        LOG_INFO("Login failed for user: %s" , username.c_str());
        return false;
    }

    LOG_INFO("User logged in: %s" , username.c_str());
    return true;
}
