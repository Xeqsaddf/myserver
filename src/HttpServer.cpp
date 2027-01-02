#include "HttpServer.h"

#include <sys/socket.h>   // socket API
#include <sys/epoll.h>    // epoll API
#include <fcntl.h>        // file descriptor flags
#include <netinet/in.h>   // address structures and byte order
#include <poll.h>         // poll for writability
#include <unistd.h>       // system calls
#include <cerrno>         // errno and error codes
#include <chrono>         // steady_clock
#include <csignal>        // SIGINT, SIGTERM, sig_atomic_t
#include <cstdio>         // perror
#include <cstdlib>        // exit
#include <cstring>
#include <exception>      // exception base class
#include <string_view>
#include <vector>

#include "Logger.h"
#include "ThreadPool.h"

namespace {
    // max request size; larger requests get 413 and the connection is closed
    constexpr size_t kMaxRequestBytes = 1024 * 1024;

    // max wait when send returns EAGAIN; on timeout the connection is closed
    constexpr int kSendTimeoutMs = 2000;

    // epoll_wait timeout, used to periodically clean up idle connections
    constexpr int kEpollTimeoutMs = 1000;

    // close a connection after it has been idle this long
    constexpr auto kIdleTimeout = std::chrono::seconds(10);

    // interval between idle connection cleanup scans
    constexpr auto kCleanupInterval = std::chrono::seconds(1);

    // thread pool queue limit; when full enqueue throws and the event loop closes the connection
    constexpr size_t kThreadPoolQueueSize = 1024;

    // SIGINT/SIGTERM only sets this flag; the main loop exits and cleans up
    volatile std::sig_atomic_t g_stop_requested = 0;

    void handleStopSignal(int) {
        g_stop_requested = 1;
    }

    // fixed 500 response for the catch path, avoiding allocation inside catch
    constexpr char kInternalErrorResponse[] =
        "HTTP/1.1 500 Internal Server Error\r\n"
        "Content-Length: 21\r\n"
        "Connection: close\r\n"
        "\r\n"
        "Internal Server Error";

    // fixed 408 response sent on idle timeout
    constexpr char kTimeoutResponse[] =
        "HTTP/1.1 408 Request Timeout\r\n"
        "Content-Length: 0\r\n"
        "Connection: close\r\n"
        "\r\n";

    // send the whole buffer
    // on a non-blocking socket send may write partially or return EAGAIN
    // on EAGAIN wait for writability with poll; returns false on timeout and the caller closes the connection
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
                auto it = connections_.find(events[n].data.fd);
                if (it == connections_.end()) continue;
                conn = it->second;

                // check the in_flight flag
                if (conn->in_flight) continue;  
                conn->in_flight = true;

                // record the latest activity time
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

        // clean up at fixed intervals so idle connections still expire while events keep arriving
        // run after event handling so connections with fresh data in this batch are not timed out
        const auto now = std::chrono::steady_clock::now();
        if (now - last_cleanup >= kCleanupInterval) {
            closeTimedOutConnections();
            last_cleanup = now;
        }
    }

    // join worker threads first, then close connections and listening fds they may still use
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
    // create server_fd
    server_fd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd_ == -1) {
        perror("socket");
        exit(EXIT_FAILURE);
    }

    // set the server address
    struct sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(port_);

    // allow port reuse even when old connections are in TIME_WAIT
    int opt = 1;
    if (setsockopt(server_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) == -1) {
        perror("setsockopt(SO_REUSEADDR)");
        exit(EXIT_FAILURE);
    }

    // bind server_fd to the server address
    if (bind(server_fd_, (struct sockaddr*)&address, sizeof(address)) == -1) {
        perror("bind");
        exit(EXIT_FAILURE);
    }

    // start listening for connections
    if (listen(server_fd_, SOMAXCONN) == -1) {
        perror("listen");
        exit(EXIT_FAILURE);
    }

    // the listening fd must be non-blocking; in ET mode accept runs until EAGAIN
    if (!setSocketNonBlocking(server_fd_)) {
        perror("setSocketNonBlocking(server_fd_)");
        exit(EXIT_FAILURE);
    }

    // reserve an fd so accept can free it and handle queued connections on EMFILE/ENFILE
    idle_fd_ = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (idle_fd_ == -1) {
        LOG_ERROR("Failed to reserve idle fd: %s", std::strerror(errno));
    }
}

void HttpServer::createEpollInstance() {
    // create the epoll instance
    epollfd_ = epoll_create1(0);
    if (epollfd_ == -1) {
        perror("epoll_create1");
        exit(EXIT_FAILURE);
    }

    // watch the listening fd for readability with edge-triggered mode
    struct epoll_event event = {};
    event.events = EPOLLIN | EPOLLET;
    event.data.fd = server_fd_;

    // register server_fd with the epoll instance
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
            // interrupted by a signal or aborted before accept, retry
            if (errno == EINTR || errno == ECONNABORTED) {
                continue;
            }
            // accept queue is empty, exit the loop
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            // out of fds: free the reserved fd, accept and close one queued connection, then restore the reserve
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

        // client fd must be non-blocking so the worker's read loop reaches EAGAIN
        if (!setSocketNonBlocking(client_sock)) {
            close(client_sock);
            continue;
        }

        // client fd uses edge-triggered mode and EPOLLONESHOT
        // EPOLLONESHOT disables the fd after one event; the worker re-arms it when done
        struct epoll_event event = {};
        event.events = EPOLLIN | EPOLLET | EPOLLONESHOT;
        event.data.fd = client_sock;
        if (epoll_ctl(epollfd_, EPOLL_CTL_ADD, client_sock, &event) == -1) {
            LOG_ERROR("epoll_ctl add failed, fd %d", client_sock);
            close(client_sock);
            continue;
        }

        // after registration succeeds, create the connection state for the event loop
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
    // acquire the request from the pool on first read and keep it on the connection
    if (!conn->request) {
        conn->request = request_pool_.acquireObject();
    }

    const int fd = conn->fd;
    char chunk[4096];
    ssize_t bytes_read = 0;
    bool too_large = false;

    // ET mode must read until EAGAIN
    while (true) {
        bytes_read = read(fd, chunk, sizeof(chunk));
        if (bytes_read > 0) {
            // append by length so \0 in the body is not truncated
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
            // peer closed and the remaining bytes cannot complete a request
            if (bytes_read == 0) {
                closeConnection(conn);
                return;
            }
            // keep buffer and request, re-arm epoll and wait for more data
            std::lock_guard<std::mutex> lock(conn_mutex_);
            conn->last_active = std::chrono::steady_clock::now();
            conn->in_flight = false;
            rearmEpollEvent(fd);
            return;
        }

        case HttpRequest::ParseResult::kOk:
            break;
    }

    // acquire the response only for a complete request
    auto response = response_pool_.acquireObject();
    *response = router_.dispatchRequest(*conn->request);
    const std::string response_str = response->toString();
    sendAll(fd, response_str);

    // short connection: one request per connection, close after sending the response
    closeConnection(conn);
}

void HttpServer::rejectTooLarge(std::shared_ptr<Connection> conn) {
    const int fd = conn->fd;
    LOG_WARNING("Request too large, fd %d", fd);
    const std::string too_large_resp =
        HttpResponse::makeErrorResponse(413, "Request Entity Too Large").toString();
    sendAll(fd, too_large_resp);

    // shut down the write side and drain remaining data to avoid a kernel RST on close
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

// close timed-out connections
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

    // close outside the lock so the main thread does not make syscalls while holding the connection lock
    for (auto& conn : expired) {
        const int fd = conn->fd;
        if (fd < 0) continue;
    
        // best-effort 408; close anyway if the send fails on the non-blocking socket
        send(fd, kTimeoutResponse, sizeof(kTimeoutResponse) - 1, MSG_NOSIGNAL);
        close(fd);
        conn->fd = -1;
    }
}

void HttpServer::rearmEpollEvent(int fd) {
    struct epoll_event event = {};
    event.events = EPOLLIN | EPOLLET | EPOLLONESHOT; // disables after one event
    event.data.fd = fd;
    epoll_ctl(epollfd_, EPOLL_CTL_MOD, fd, &event);
}

bool HttpServer::setSocketNonBlocking(int fd) {
    // read current flags
    const int flags = fcntl(fd, F_GETFL, 0); 
    if (flags == -1) {
        LOG_ERROR("fcntl(F_GETFL) failed, fd %d", fd);
        return false;
    }

    // add the non-blocking flag
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        LOG_ERROR("fcntl(F_SETFL) failed, fd %d", fd);
        return false;
    }
    return true;
}
