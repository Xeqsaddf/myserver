#include "HttpServer.h"

#include <sys/socket.h>   // 套接字接口
#include <sys/epoll.h>    // epoll 接口
#include <fcntl.h>        // 文件描述符标志
#include <netinet/in.h>   // 地址结构体和字节序
#include <poll.h>         // poll 等待可写
#include <unistd.h>       // 系统调用
#include <cerrno>         // errno 和错误码
#include <chrono>         // steady_clock
#include <csignal>        // SIGINT, SIGTERM, sig_atomic_t
#include <cstdio>         // perror
#include <cstdlib>        // exit
#include <cstring>
#include <exception>      // 异常基类
#include <string_view>
#include <vector>

#include "Logger.h"
#include "ThreadPool.h"

namespace {
    // 单个请求允许的最大字节数，超过后回 413 并关闭连接
    constexpr size_t kMaxRequestBytes = 1024 * 1024;

    // send 返回 EAGAIN 时的最长等待时间，超时后关闭连接
    constexpr int kSendTimeoutMs = 2000;

    // epoll_wait 的超时时间，用来定期清理空闲连接
    constexpr int kEpollTimeoutMs = 1000;

    // 连接空闲超过这个时间后关闭
    constexpr auto kIdleTimeout = std::chrono::seconds(10);

    // 清理空闲连接的检查间隔
    constexpr auto kCleanupInterval = std::chrono::seconds(1);

    // 线程池等待队列上限，队列满时 enqueue 抛异常，由事件循环关闭该连接
    constexpr size_t kThreadPoolQueueSize = 1024;

    // 收到 SIGINT/SIGTERM 时只设置这个标志，由主循环退出并完成清理
    volatile std::sig_atomic_t g_stop_requested = 0;

    void handleStopSignal(int) {
        g_stop_requested = 1;
    }

    // 异常兜底使用的固定 500 响应，避免在 catch 里分配内存
    constexpr char kInternalErrorResponse[] =
        "HTTP/1.1 500 Internal Server Error\r\n"
        "Content-Length: 21\r\n"
        "Connection: close\r\n"
        "\r\n"
        "Internal Server Error";

    // 连接空闲超时时发送的固定 408 响应
    constexpr char kTimeoutResponse[] =
        "HTTP/1.1 408 Request Timeout\r\n"
        "Content-Length: 0\r\n"
        "Connection: close\r\n"
        "\r\n";

    // 把整个缓冲区发送出去
    // 非阻塞 socket 上 send 可能部分写或返回 EAGAIN
    // EAGAIN 时用 poll 等待可写，超时返回 false，由调用方关闭连接
    bool sendAll(int fd, std::string_view data) {
        size_t sent = 0;
        while (sent < data.size()) {
            const ssize_t n = send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
            if (n > 0) {
                sent += static_cast<size_t>(n);
                continue;
            }
            if (n == 0) {
                LOG_ERROR("send returned 0, fd %d", fd);
                return false;
            }
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                struct pollfd pfd = {};
                pfd.fd = fd;
                pfd.events = POLLOUT;
                const int rc = poll(&pfd, 1, kSendTimeoutMs);
                if (rc > 0) {
                    continue;
                }
                if (rc == -1 && errno == EINTR) {
                    continue;
                }
                LOG_ERROR("send timed out or poll failed, fd %d", fd);
                return false;
            }
            LOG_ERROR("send failed, fd %d, errno %d", fd, errno);
            return false;
        }
        return true;
    }
}  // namespace

HttpServer::HttpServer(int port, int max_events, Database& db)
    : server_fd_(-1), epollfd_(-1), idle_fd_(-1), port_(port),
      max_events_(max_events), db_(db) {}

void HttpServer::registerRoutes() {
    router_.addRoute("GET", "/", [](const HttpRequest& req) {
        HttpResponse response;
        response.setStatusCode(200);
        response.setBody("Hello, World!");
        return response;
    });

    router_.registerDatabaseRoutes(db_);
    router_.registerBenchmarkRoutes();
}

void HttpServer::runEventLoop() {
    if (max_events_ <= 0) {
        LOG_ERROR("max_events must be positive");
        exit(EXIT_FAILURE);
    }

    std::signal(SIGINT, handleStopSignal);
    std::signal(SIGTERM, handleStopSignal);

    createListeningSocket();
    createEpollInstance();

    auto pool = std::make_unique<ThreadPool>(16, kThreadPoolQueueSize);
    std::vector<struct epoll_event> events(static_cast<size_t>(max_events_));
    auto last_cleanup = std::chrono::steady_clock::now();

    while (!g_stop_requested) {
        const int nfds = epoll_wait(epollfd_, events.data(), max_events_, kEpollTimeoutMs);
        if (nfds == -1) {
            if (errno == EINTR) {
                continue;
            }
            LOG_ERROR("epoll_wait failed: %s", std::strerror(errno));
            exit(EXIT_FAILURE);
        }

        for (int n = 0; n < nfds; ++n) {
            // server_fd: accept connections
            if (events[n].data.fd == server_fd_) {
                acceptPendingConnections();
                continue;
            }

            // client_fd
            std::shared_ptr<Connection> conn;
            {
                std::lock_guard<std::mutex> lock(conn_mutex_);

                // 找到 fd 对应的连接状态
                auto it = connections_.find(events[n].data.fd);
                if (it == connections_.end()) continue;
                conn = it->second; // 拷贝连接状态 

                // 检查 in_flight 标志
                if (conn->in_flight) continue;  
                conn->in_flight = true;

                // 记录最新处理时间
                conn->last_active = std::chrono::steady_clock::now();
            }

            try {
                pool->enqueue([this, conn]() {
                    this->handleConnectionTask(conn);
                });
            } catch (const std::exception& e) {
                LOG_ERROR("enqueue failed, fd %d: %s", conn->fd, e.what());
                {
                    std::lock_guard<std::mutex> lock(conn_mutex_);
                    conn->in_flight = false;
                }      
                closeConnection(conn);
            }
        }

        // 按固定间隔清理，避免持续有事件时 nfds 一直不为 0、空闲连接永不过期
        // 放在事件处理之后，避免当前 events 中刚有数据的连接被误判超时
        const auto now = std::chrono::steady_clock::now();
        if (now - last_cleanup >= kCleanupInterval) {
            closeTimedOutConnections();
            last_cleanup = now;
        }
    }

    // 先等待工作线程退出，再关闭它们可能还在使用的连接和监听 fd
    pool.reset();
    closeAllConnections();
    if (idle_fd_ >= 0) {
        close(idle_fd_);
        idle_fd_ = -1;
    }
    if (server_fd_ >= 0) {
        close(server_fd_);
        server_fd_ = -1;
    }
    if (epollfd_ >= 0) {
        close(epollfd_);
        epollfd_ = -1;
    }
}

void HttpServer::createListeningSocket() {
    // 创建 server_fd
    server_fd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd_ == -1) {
        perror("socket");
        exit(EXIT_FAILURE);
    }

    // 设置服务器地址
    struct sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(port_);

    // 允许端口重用，即使旧连接处于 TIME_WAIT 状态
    int opt = 1;
    if (setsockopt(server_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) == -1) {
        perror("setsockopt(SO_REUSEADDR)");
        exit(EXIT_FAILURE);
    }

    // 绑定 server_fd 和服务器地址
    if (bind(server_fd_, (struct sockaddr*)&address, sizeof(address)) == -1) {
        perror("bind");
        exit(EXIT_FAILURE);
    }

    // 开始监听连接
    if (listen(server_fd_, SOMAXCONN) == -1) {
        perror("listen");
        exit(EXIT_FAILURE);
    }

    // 监听 fd 也必须非阻塞，ET 模式下 accept 要循环到 EAGAIN
    if (!setSocketNonBlocking(server_fd_)) {
        perror("setSocketNonBlocking(server_fd_)");
        exit(EXIT_FAILURE);
    }

    // 预留一个 fd，accept 遇到 EMFILE/ENFILE 时释放它处理排队连接
    idle_fd_ = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (idle_fd_ == -1) {
        LOG_ERROR("Failed to reserve idle fd: %s", std::strerror(errno));
    }
}

void HttpServer::createEpollInstance() {
    // 创建 epoll 实例
    epollfd_ = epoll_create1(0);
    if (epollfd_ == -1) {
        perror("epoll_create1");
        exit(EXIT_FAILURE);
    }

    // 监听 fd 关注可读事件，使用边缘触发
    struct epoll_event event = {};
    event.events = EPOLLIN | EPOLLET;
    event.data.fd = server_fd_;

    // 将 server_fd 注册到 epoll 实例中
    if (epoll_ctl(epollfd_, EPOLL_CTL_ADD, server_fd_, &event) == -1) {
        perror("epoll_ctl(EPOLL_CTL_ADD)");
        exit(EXIT_FAILURE);
    }
}

void HttpServer::acceptPendingConnections() {
    while (!g_stop_requested) {

        struct sockaddr_in client_addr;
        socklen_t client_addrlen = sizeof(client_addr);

        const int client_sock = accept(
            server_fd_, (struct sockaddr*)&client_addr, &client_addrlen);
        if (client_sock == -1) {
            // 信号打断或连接在 accept 前中止，重试
            if (errno == EINTR || errno == ECONNABORTED) {
                continue;
            }
            // 连接队列已空，循环正常退出
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            // fd 用尽：释放预留 fd，接纳并关闭一个排队连接，恢复预留
            if (errno == EMFILE || errno == ENFILE) {
                const int err = errno;
                LOG_ERROR("accept hit fd limit, errno %d", err);
                if (!dropOnePendingConnection()) {
                    break;
                }
                continue;
            }
            LOG_ERROR("Error accepting new connection");
            break;
        }

        // 客户端 fd 必须非阻塞，工作线程的读循环要读到 EAGAIN
        if (!setSocketNonBlocking(client_sock)) {
            close(client_sock);
            continue;
        }

        // 客户端 fd 使用边缘触发和 EPOLLONESHOT
        // EPOLLONESHOT 让 fd 在一次事件后失能，处理完由工作线程重新挂回
        struct epoll_event event = {};
        event.events = EPOLLIN | EPOLLET | EPOLLONESHOT;
        event.data.fd = client_sock;
        if (epoll_ctl(epollfd_, EPOLL_CTL_ADD, client_sock, &event) == -1) {
            LOG_ERROR("epoll_ctl add failed, fd %d", client_sock);
            close(client_sock);
            continue;
        }

        // 注册成功后创建连接状态，交给事件循环管理
        try {
            auto conn = std::make_shared<Connection>();
            conn->fd = client_sock;
            conn->last_active = std::chrono::steady_clock::now();
            std::lock_guard<std::mutex> lock(conn_mutex_);
            connections_[client_sock] = conn;
        } catch (const std::exception& e) {
            LOG_ERROR("create connection failed, fd %d: %s", client_sock, e.what());
            close(client_sock);
        }
    }
}

bool HttpServer::dropOnePendingConnection() {
    if (idle_fd_ < 0) {
        return false;
    }

    close(idle_fd_);
    idle_fd_ = -1;

    const int dropped = accept(server_fd_, nullptr, nullptr);
    if (dropped >= 0) {
        close(dropped);
    }

    idle_fd_ = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (idle_fd_ < 0) {
        LOG_ERROR("Failed to reopen idle fd: %s", std::strerror(errno));
        return false;
    }
    return true;
}

void HttpServer::handleConnectionTask(std::shared_ptr<Connection> conn) {
    try {
        processHttpRequest(conn);
    } catch (const std::exception& e) {
        LOG_ERROR("handleConnectionTask exception, fd %d: %s", conn->fd, e.what());
        sendAll(conn->fd, kInternalErrorResponse);
        closeConnection(conn);
    } catch (...) {
        LOG_ERROR("handleConnectionTask unknown exception, fd %d", conn->fd);
        sendAll(conn->fd, kInternalErrorResponse);
        closeConnection(conn);
    }
}

void HttpServer::processHttpRequest(std::shared_ptr<Connection> conn) {
    // 第一次可读时才从池中取请求对象，之后一直留在连接里
    if (!conn->request) {
        conn->request = request_pool_.acquireObject();
    }

    const int fd = conn->fd;
    char chunk[4096];
    ssize_t bytes_read = 0;
    bool too_large = false;

    // ET 模式必须循环读到 EAGAIN
    while (true) {
        bytes_read = read(fd, chunk, sizeof(chunk));
        if (bytes_read > 0) {
            // 按长度追加，请求体中的 \0 不会被截断
            conn->buffer.append(chunk, static_cast<size_t>(bytes_read));
            if (conn->buffer.size() > kMaxRequestBytes) {
                too_large = true;
                break;
            }
            continue;
        }
        if (bytes_read == 0) break;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;

        LOG_ERROR("Error reading from socket %d", fd);
        closeConnection(conn);

        return;
    }

    if (too_large) {
        rejectTooLarge(conn);
        return;
    }

    switch (conn->request->parse(conn->buffer)) {
        case HttpRequest::ParseResult::kError: {
            const std::string bad =
                HttpResponse::makeErrorResponse(400, "Bad Request").toString();
            sendAll(fd, bad);
            closeConnection(conn);
            return;
        }

        case HttpRequest::ParseResult::kTooLarge: {
            rejectTooLarge(conn);
            return;
        }

        case HttpRequest::ParseResult::kIncomplete: {
            // 对端关闭，剩下的字节凑不齐完整请求
            if (bytes_read == 0) {
                closeConnection(conn);
                return;
            }
            // 保留缓冲区和请求对象，重新挂回 epoll 等下一批数据
            std::lock_guard<std::mutex> lock(conn_mutex_);
            conn->last_active = std::chrono::steady_clock::now();
            conn->in_flight = false;
            rearmEpollEvent(fd);
            return;
        }

        case HttpRequest::ParseResult::kOk:
            break;
    }

    // 完整请求才借出响应对象
    auto response = response_pool_.acquireObject();
    *response = router_.dispatchRequest(*conn->request);
    const std::string response_str = response->toString();
    sendAll(fd, response_str);

    // 短连接，一请求一连接，响应发完就关闭
    closeConnection(conn);
}

void HttpServer::rejectTooLarge(std::shared_ptr<Connection> conn) {
    const int fd = conn->fd;
    LOG_WARNING("Request too large, fd %d", fd);
    const std::string too_large_resp =
        HttpResponse::makeErrorResponse(413, "Request Entity Too Large").toString();
    sendAll(fd, too_large_resp);

    // 先关闭写方向，再排空剩余数据，避免 close 时内核发送 RST
    shutdown(fd, SHUT_WR);
    char discard[4096];
    while (true) {
        const ssize_t n = read(fd, discard, sizeof(discard));
        if (n > 0) {
            continue;
        }
        if (n == -1 && errno == EINTR) {
            continue;
        }
        break;
    }
    closeConnection(conn);
}

void HttpServer::closeConnection(std::shared_ptr<Connection> conn) {
    const int fd = conn->fd;
    if (fd < 0) {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(conn_mutex_);
        auto it = connections_.find(fd);
        if (it != connections_.end() && it->second == conn) {
            connections_.erase(it);
        }
    }

    close(fd);
    conn->fd = -1;
}

void HttpServer::closeAllConnections() {
    std::vector<std::shared_ptr<Connection>> conns;
    {
        std::lock_guard<std::mutex> lock(conn_mutex_);
        conns.reserve(connections_.size());
        for (auto& entry : connections_) {
            conns.push_back(entry.second);
        }
        connections_.clear();
    }

    for (auto& conn : conns) {
        if (conn->fd >= 0) {
            close(conn->fd);
            conn->fd = -1;
        }
    }
}

// 关闭超时连接
void HttpServer::closeTimedOutConnections() {
    std::vector<std::shared_ptr<Connection>> expired;
    const auto now = std::chrono::steady_clock::now();

    {
        std::lock_guard<std::mutex> lock(conn_mutex_);
        for (auto it = connections_.begin(); it != connections_.end();) {
            auto& conn = it->second;
            if (!conn->in_flight && now - conn->last_active > kIdleTimeout) {
                expired.push_back(conn);
                it = connections_.erase(it);
            } else {
                ++it;
            }
        }
    }

    // 锁外关闭，避免在主线程持有连接锁时做系统调用
    for (auto& conn : expired) {
        const int fd = conn->fd;
        if (fd < 0) continue;
    
        // 尽力发送 408，非阻塞 socket 上发送失败也直接关闭
        send(fd, kTimeoutResponse, sizeof(kTimeoutResponse) - 1, MSG_NOSIGNAL);
        close(fd);
        conn->fd = -1;
    }
}

void HttpServer::rearmEpollEvent(int fd) {
    struct epoll_event event = {};
    event.events = EPOLLIN | EPOLLET | EPOLLONESHOT; // 事件触发后自动失效
    event.data.fd = fd;
    epoll_ctl(epollfd_, EPOLL_CTL_MOD, fd, &event);
}

bool HttpServer::setSocketNonBlocking(int fd) {
    // 读取标志位
    const int flags = fcntl(fd, F_GETFL, 0); 
    if (flags == -1) {
        LOG_ERROR("fcntl(F_GETFL) failed, fd %d", fd);
        return false;
    }

    // 添加非阻塞标志位
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        LOG_ERROR("fcntl(F_SETFL) failed, fd %d", fd);
        return false;
    }
    return true;
}
