#include "Router.h"

#include <cstddef>    // std::size_t
#include <fstream>    // 文件输入流
#include <sstream>    // 字符串流

#include "Logger.h"

namespace {
    constexpr std::size_t kMaxUsernameLength = 64;
    constexpr std::size_t kMaxPasswordLength = 128;

    // 表单字段必须非空、长度受限，且不含 NUL 和其他控制字符
    bool isValidCredentialField(const std::string& value, std::size_t max_length) {
        if (value.empty() || value.size() > max_length) {
            return false;
        }
        for (char ch : value) {
            const unsigned char c = static_cast<unsigned char>(ch);
            if (c < 0x20 || c == 0x7f) {
                return false;
            }
        }
        return true;
    }
}  // namespace

void Router::addRoute(const std::string& method,
                      const std::string& path,
                      HandlerFunc handler) {
    routes_[method + "|" + path] = handler;
}

std::string Router::readFile(const std::string& file_path) {
    std::ifstream file(file_path);

    // 打不开时返回错误文本
    if (!file.is_open()) {
        return "Error: Unable to open file " + file_path;
    }

    // 一次性读入整个文件
    std::stringstream buffer;
    buffer << file.rdbuf();

    return buffer.str();
}

void Router::registerDatabaseRoutes(Database& db) {
    // GET /login 和 GET /register 直接返回静态页面
    addRoute("GET", "/login", [this](const HttpRequest& req) {
        HttpResponse response;
        response.setStatusCode(200);
        response.setHeader("Content-Type", "text/html");
        response.setBody(readFile("UI/login.html"));
        return response;
    });

    addRoute("GET", "/register", [this](const HttpRequest& req) {
        HttpResponse response;
        response.setStatusCode(200);
        response.setHeader("Content-Type", "text/html");
        response.setBody(readFile("UI/register.html"));
        return response;
    });

    // 登录成功后的欢迎页，POST /login 的 303 重定向目标
    addRoute("GET", "/home", [this](const HttpRequest& req) {
        HttpResponse response;
        response.setStatusCode(200);
        response.setHeader("Content-Type", "text/html");
        response.setBody(readFile("UI/home.html"));
        return response;
    });

    // 注册路由
    addRoute("POST", "/register", [&db](const HttpRequest& req) {
        // 用 find()：operator[] 在键缺失时会插入空字符串，空账号会被写进数据库
        const auto& params = req.getFormParams();
        const auto user_it = params.find("username");
        const auto pass_it = params.find("password");
        if (user_it == params.end() || pass_it == params.end() ||
            !isValidCredentialField(user_it->second, kMaxUsernameLength) ||
            !isValidCredentialField(pass_it->second, kMaxPasswordLength)) {
            return HttpResponse::makeErrorResponse(400, "Invalid username or password");
        }
        const std::string& username = user_it->second;
        const std::string& password = pass_it->second;
        if (db.registerUser(username, password)) {
            // 303 让客户端用 GET 访问 Location，刷新不会重复提交表单
            HttpResponse response;
            response.setStatusCode(303);
            response.setHeader("Location", "/login");
            return response;
        } else {
            // 所有注册失败都返回 400，不区分用户名已存在和数据库错误
            return HttpResponse::makeErrorResponse(400, "Register Failed!");
        }
    });

    // 登录路由
    addRoute("POST", "/login", [&db](const HttpRequest& req) {
        const auto& params = req.getFormParams();
        const auto user_it = params.find("username");
        const auto pass_it = params.find("password");
        if (user_it == params.end() || pass_it == params.end() ||
            !isValidCredentialField(user_it->second, kMaxUsernameLength) ||
            !isValidCredentialField(pass_it->second, kMaxPasswordLength)) {
            return HttpResponse::makeErrorResponse(
                400,
                "Invalid username or password"
            );
        }
        const std::string& username = user_it->second;
        const std::string& password = pass_it->second;
        LOG_INFO("Start check user info");
        if (db.loginUser(username, password)) {
            // 登录成功 303 跳到欢迎页，刷新不会重复提交
            HttpResponse response;
            response.setStatusCode(303);
            response.setHeader("Location", "/home");
            LOG_INFO("Login Success!");
            return response;
        } else {
            // 登录失败返回 401，不区分用户不存在和密码错误
            HttpResponse response;
            response.setStatusCode(401);
            response.setHeader("Content-Type", "text/html");
            response.setBody("<html><body><h2>Login Failed</h2></body></html>");
            return response;
        }
    });
}

void Router::registerBenchmarkRoutes() {
    // IO 任务
    addRoute("GET", "/io", [this](const HttpRequest& req) {
        // 每个请求读同一个文件 1000 次，累加字节数
        constexpr int kReadLoops = 1000;
        size_t total_bytes = 0;
        for (int i = 0; i < kReadLoops; ++i) {
            total_bytes += readFile("UI/login.html").size();
        }

        HttpResponse response;
        response.setStatusCode(200);
        response.setBody("io ok, bytes read: " + std::to_string(total_bytes));
        return response;
    });

    // CPU 任务
    addRoute("GET", "/cpu", [](const HttpRequest& req) {
        int kFibN = 32;  // 约 700 万次递归调用
        static const auto fib =
            [](auto&& self, uint64_t n) -> uint64_t {
                return n < 2 ? n : self(self, n - 1) + self(self, n - 2);
            };
        uint64_t result = fib(fib, kFibN);

        HttpResponse response;
        response.setStatusCode(200);
        response.setBody(
            "cpu ok, fib(" + std::to_string(kFibN) + ") = " +
            std::to_string(result)
        );
        return response;
    });
}

HttpResponse Router::dispatchRequest(const HttpRequest& request) {
    std::string key = request.getMethodString() + "|" + request.getPath();
    
    if (routes_.count(key)) return routes_[key](request);
    else return HttpResponse::makeErrorResponse(404, "Not Found");
}
