#pragma once

#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "Router.h"
#include "HttpRequest.h"
#include "HttpResponse.h"
#include "Database.h"
#include "MemoryPool.h"

class HttpServer {
public:
    // port 是监听端口，max_events 限制一次 epoll_wait 返回的事件数
    // db 按引用持有，调用方必须保证它比 HttpServer 活得久
    HttpServer(int port, int max_events, Database& db);

    // 注册路由，必须在 runEventLoop 之前调用
    // 运行期路由表会被工作线程并发读，不能再写
    void registerRoutes();

    // 主循环：单线程 epoll 事件分发，业务处理交给线程池，函数不会返回
    void runEventLoop();

private:
    // 一条客户端连接的状态
    struct Connection {
        int fd = -1;                                        // 客户端 fd
        std::string buffer;                                 // 已收到但还没解析完的字节
        std::shared_ptr<HttpRequest> request;               // 第一次可读时从池中取出
        std::chrono::steady_clock::time_point last_active;  // 最后活跃时间
        bool in_flight = false;                             // 是否加入线程池但未处理
    };

    // 创建监听套接字并开始监听
    void createListeningSocket();

    // 创建 epoll 实例并注册监听套接字
    void createEpollInstance();

    // 循环 accept 直到连接队列为空
    void acceptPendingConnections();

    // 工作线程入口，负责异常边界
    void handleConnectionTask(std::shared_ptr<Connection> conn);

    // 处理一条连接的当前一轮可读事件
    void processHttpRequest(std::shared_ptr<Connection> conn);

    // 从连接表删除并关闭 fd
    void closeConnection(std::shared_ptr<Connection> conn);

    // 关闭空闲时间超过阈值的连接
    void closeTimedOutConnections();

    // 关闭所有剩余连接，进程退出前调用
    void closeAllConnections();

    // 对超过大小限制的请求回 413 并关闭连接
    void rejectTooLarge(std::shared_ptr<Connection> conn);

    // 释放预留 fd，接纳并关闭一个排队连接，再重新预留
    bool dropOnePendingConnection();

    // 把客户端 fd 重新挂回 epoll
    void rearmEpollEvent(int fd);

    // 设置 fd 非阻塞，失败返回 false
    bool setSocketNonBlocking(int fd);

    int server_fd_;
    int epollfd_;
    int idle_fd_;  // 预留的备用 fd，accept 遇到 EMFILE 时释放它腾出位置
    int port_;
    int max_events_;
    Router router_;
    Database& db_;
    MemoryPool<HttpRequest> request_pool_{100};
    MemoryPool<HttpResponse> response_pool_{100};
    // fd 到连接状态的映射，由 conn_mutex_ 保护
    std::unordered_map<int, std::shared_ptr<Connection>> connections_;
    mutable std::mutex conn_mutex_;
};
