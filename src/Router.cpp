#include "Router.h"

#include <cstddef>
#include <fstream>
#include <sstream>

#include "Logger.h"

namespace {
    constexpr std::size_t kMaxUsernameLength = 64;
    constexpr std::size_t kMaxPasswordLength = 128;

    // form fields must be non-empty, within the length limit, and free of NUL and other control characters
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

    // only return the failed text
    if (!file.is_open()) {
        return "Error: Unable to open file " + file_path;
    }

    std::stringstream buffer;
    buffer << file.rdbuf();

    return buffer.str();
}

void Router::registerDatabaseRoutes(Database& db) {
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

    // welcome page after login, target of the 303 redirect from POST /login
    addRoute("GET", "/home", [this](const HttpRequest& req) {
        HttpResponse response;
        response.setStatusCode(200);
        response.setHeader("Content-Type", "text/html");
        response.setBody(readFile("UI/home.html"));
        return response;
    });

    addRoute("POST", "/register", [&db](const HttpRequest& req) {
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
            // 303 makes the client GET Location, so refresh does not resubmit the form
            HttpResponse response;
            response.setStatusCode(303);
            response.setHeader("Location", "/login");
            return response;
        } else {
            // all registration failures return 400, hiding whether the username exists or the database failed
            return HttpResponse::makeErrorResponse(400, "Register Failed!");
        }
    });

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
            HttpResponse response;
            response.setStatusCode(303);
            response.setHeader("Location", "/home");
            LOG_INFO("Login Success!");
            return response;
        } else {
            // login failure returns 401, hiding whether the user exists or the password is wrong
            HttpResponse response;
            response.setStatusCode(401);
            response.setHeader("Content-Type", "text/html");
            response.setBody("<html><body><h2>Login Failed</h2></body></html>");
            return response;
        }
    });
}

void Router::registerBenchmarkRoutes() {
    // IO task
    addRoute("GET", "/io", [this](const HttpRequest& req) {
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

    // CPU task
    addRoute("GET", "/cpu", [](const HttpRequest& req) {
        int kFibN = 32;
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
    
    if (routes_.count(key)) {
        return routes_[key](request);
    } else {
        return HttpResponse::makeErrorResponse(404, "Not Found");
    }
}
