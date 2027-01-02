#pragma once
#include <sqlite3.h>
#include <string>
#include <mutex>

class Database {
public:
    Database(const std::string& db_path);
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    Database(Database&&) = delete;
    Database& operator=(Database&&) = delete;

    bool registerUser(const std::string& username, const std::string& password);
    bool loginUser(const std::string& username, const std::string& password);
    
private:
    sqlite3* db_;
    sqlite3_stmt* insert_stmt_;
    sqlite3_stmt* select_stmt_;
    std::mutex db_mutex_;
};
