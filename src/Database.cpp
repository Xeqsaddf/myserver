#include "Database.h"

#include <stdexcept>
#include <string>

#include "Logger.h"

namespace {
    constexpr const char* kInsertSQL = 
        "INSERT INTO users (username, password) VALUES (?, ?);";

    constexpr const char* kSelectSQL = 
        "SELECT password FROM users WHERE username = ?;";
};

Database::Database(const std::string& db_path)
    : db_(nullptr), insert_stmt_(nullptr), select_stmt_(nullptr) {
    if (sqlite3_open(db_path.c_str(), &db_) != SQLITE_OK) {
        sqlite3_close(db_);
        throw std::runtime_error("Failed to open database");
    }

    const char* sql = 
        "CREATE TABLE IF NOT EXISTS users (username TEXT PRIMARY KEY, password TEXT);";
    char* errmsg = nullptr;
    if (sqlite3_exec(db_, sql, 0, 0, &errmsg) != SQLITE_OK) {
        const std::string message = (errmsg != nullptr ? errmsg : "unknown error");
        sqlite3_free(errmsg);
        sqlite3_close(db_);
        throw std::runtime_error("Failed to create table: " + message);
    }

    if (sqlite3_prepare_v2(db_, kInsertSQL, -1, &insert_stmt_, nullptr) != SQLITE_OK) {
        const std::string message = sqlite3_errmsg(db_);
        sqlite3_close(db_);
        throw std::runtime_error("Failed to prepare insert SQL: " + message);
    }
    if (sqlite3_prepare_v2(db_, kSelectSQL, -1, &select_stmt_, nullptr) != SQLITE_OK) {
        const std::string message = sqlite3_errmsg(db_);
        sqlite3_finalize(insert_stmt_);
        sqlite3_close(db_);
        throw std::runtime_error("Failed to prepare select SQL: " + message);
    }
}

Database::~Database() {
    sqlite3_finalize(insert_stmt_);
    sqlite3_finalize(select_stmt_);

    const int rc = sqlite3_close(db_);
    if (rc != SQLITE_OK) {
        LOG_ERROR("Failed to close database: %s", sqlite3_errmsg(db_));
    }
}

bool Database::registerUser(const std::string& username, const std::string& password) {
    std::lock_guard<std::mutex> guard(db_mutex_);
    sqlite3_reset(insert_stmt_);

    // bind
    if (sqlite3_bind_text(insert_stmt_, 1, username.c_str(),
                          static_cast<int>(username.size()),
                          SQLITE_TRANSIENT) != SQLITE_OK) {
        LOG_ERROR("Failed to bind username: %s", sqlite3_errmsg(db_));
        return false;
    }
    if (sqlite3_bind_text(insert_stmt_, 2, password.c_str(),
                          static_cast<int>(password.size()),
                          SQLITE_TRANSIENT) != SQLITE_OK) {
        LOG_ERROR("Failed to bind password: %s", sqlite3_errmsg(db_));
        return false;
    }
   
    // execute
    const int rc = sqlite3_step(insert_stmt_);
    sqlite3_reset(insert_stmt_);
    if (rc != SQLITE_DONE) {
        LOG_INFO("Registration failed for user: %s: %s", username.c_str(), sqlite3_errmsg(db_));
        return false;
    }

    LOG_INFO("User registered: %s", username.c_str());
    return true;
}

bool Database::loginUser(const std::string& username, const std::string& password) {
    std::lock_guard<std::mutex> guard(db_mutex_);
    sqlite3_reset(select_stmt_);

    // bind username
    if (sqlite3_bind_text(select_stmt_, 1, username.c_str(),
                          static_cast<int>(username.size()),
                          SQLITE_TRANSIENT) != SQLITE_OK) {
        LOG_ERROR("Failed to bind username: %s", sqlite3_errmsg(db_));
        return false;
    }

    const int rc = sqlite3_step(select_stmt_);
    if (rc != SQLITE_ROW) {
        if (rc == SQLITE_DONE) {
            LOG_INFO("User not found: %s", username.c_str());
        } else {
            LOG_ERROR("Failed to query user %s: %s", username.c_str(), sqlite3_errmsg(db_));
        }
        sqlite3_reset(select_stmt_);
        return false;
    }

    // get password column
    const unsigned char* stored_password = sqlite3_column_text(select_stmt_, 0);
    if (stored_password == nullptr) {
        sqlite3_reset(select_stmt_);
        LOG_INFO("Login failed for user: %s" , username.c_str());
        return false;
    }

    std::string password_str(
        reinterpret_cast<const char*>(stored_password),
        static_cast<std::size_t>(sqlite3_column_bytes(select_stmt_, 0)));
    if (password != password_str) {
        LOG_INFO("Login failed for user: %s" , username.c_str());
        return false;
    }
    sqlite3_reset(select_stmt_);

    LOG_INFO("User logged in: %s" , username.c_str());
    return true;
}
