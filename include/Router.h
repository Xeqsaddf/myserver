#pragma once
#include <string>
#include <unordered_map>
#include <functional>
#include "HttpRequest.h"
#include "HttpResponse.h"
#include "Database.h"


class Router {
public:
    using HandlerFunc = std::function<HttpResponse(const HttpRequest&)>;

    void addRoute(const std::string& method, const std::string& path, HandlerFunc handler);
   
    std::string readFile(const std::string& file_path);

    void registerDatabaseRoutes(Database& db);
    void registerBenchmarkRoutes();

    HttpResponse dispatchRequest(const HttpRequest& request);

private:
    std::unordered_map<std::string, HandlerFunc> routes_;
};
