#include "HttpServer.h"
#include "Database.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>

int main(int argc, char* argv[]) {
    // 忽略 SIGPIPE 信号，防止对端意外关闭向主进程发送信号
    std::signal(SIGPIPE, SIG_IGN); 

    int port = 8080;
    if (argc > 1) {
        const std::string arg = argv[1];
        try { // 检验端口号是否合法
            std::size_t pos = 0;
            port = std::stoi(arg, &pos);
            if (pos != arg.size() || port < 1 || port > 65535) {
                std::fprintf(stderr, "Invalid port: %s\n", arg.c_str());
                return EXIT_FAILURE;
            }
        } catch (const std::exception&) {
            std::fprintf(stderr, "Invalid port: %s\n", arg.c_str());
            return EXIT_FAILURE;
        }
    }

    Database db("users.db");
    HttpServer server(port, 10, db);
    server.registerRoutes();
    server.runEventLoop();
    
    return 0;
}
