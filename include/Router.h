#pragma once
#include <string>
#include <unordered_map>
#include <functional>
#include "HttpRequest.h"
#include "HttpResponse.h"
#include "Database.h"

// 把 HTTP 方法和路径映射到处理函数
class Router {
public:
    // 处理函数签名：接收请求，返回响应
    using HandlerFunc = std::function<HttpResponse(const HttpRequest&)>;

    // 用 "<method>|<path>" 作为哈希表的键
    // 相同键重复注册会覆盖之前的处理函数
    // 路径精确匹配，不支持 /user/:id 这种模式
    void addRoute(const std::string& method, const std::string& path, HandlerFunc handler);

    // 读取整个文件，路径相对进程工作目录
    std::string readFile(const std::string& file_path);

    // 注册数据库相关路由
    void registerDatabaseRoutes(Database& db);

    // 注册压测路由：IO 密集和 CPU 密集场景
    void registerBenchmarkRoutes();

    // 查找方法和路径，命中时调用处理函数并返回响应，未命中返回 404
    HttpResponse dispatchRequest(const HttpRequest& request);

private:
    std::unordered_map<std::string, HandlerFunc> routes_;
};
