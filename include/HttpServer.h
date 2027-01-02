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
    HttpServer(int port, int max_events, Database& db);
    void registerRoutes();
    void runEventLoop();
private:
    // status of one client conncection
    struct Connection {
        int fd = -1;
        std::string buffer;                             
        std::shared_ptr<HttpRequest> request;
        std::chrono::steady_clock::time_point last_active;
        bool in_flight = false; // enqueue but not handle
    };

    void createListeningSocket();
    void createEpollInstance();
    void acceptPendingConnections();

    void handleConnectionTask(std::shared_ptr<Connection> conn);
    void processHttpRequest(std::shared_ptr<Connection> conn);

    void closeConnection(std::shared_ptr<Connection> conn);
    void closeTimedOutConnections();
    void closeAllConnections();


    void rejectTooLarge(std::shared_ptr<Connection> conn);
    bool dropOnePendingConnection();

 
    void rearmEpollEvent(int fd);
    bool setSocketNonBlocking(int fd);

    int server_fd_;
    int epollfd_;
    int idle_fd_;
    int port_;
    int max_events_;

    Router router_;
    Database& db_;
    MemoryPool<HttpRequest> request_pool_{100};
    MemoryPool<HttpResponse> response_pool_{100};

    mutable std::mutex conn_mutex_;
    std::unordered_map<int, std::shared_ptr<Connection>> connections_;
    
};
