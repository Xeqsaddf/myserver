#include "HttpResponse.h"

#include <sstream>   // 字符串流

HttpResponse::HttpResponse(int code) : status_code_(code) {}

void HttpResponse::setStatusCode(int code) {
    status_code_ = code;
}

void HttpResponse::setHeader(const std::string& name, const std::string& value) {
    headers_[name] = value;
}

void HttpResponse::setBody(const std::string& b) {
    body_ = b;
}

HttpResponse HttpResponse::makeErrorResponse(int code, const std::string& message) {
    HttpResponse response(code);
    response.setHeader("Content-Type", "text/plain; charset=utf-8");
    response.setBody(message);
    return response;
}

std::string HttpResponse::toString() const {
    std::ostringstream oss;

    // 状态行
    oss << "HTTP/1.1 " << status_code_ << " " << reasonPhrase() << "\r\n";

    // 我来组成头部
    for (const auto& header : headers_) {
        // 跳过调用方设置的 Content-Length，避免和下面的实际长度冲突
        if (header.first == "Content-Length") continue;
        oss << header.first << ": " << header.second << "\r\n";
    }

    oss << "Content-Length: " << body_.size() << "\r\n"; // 显式给出正文长度
    oss << "Connection: close\r\n";                      // 一请求一连接
    oss << "\r\n" << body_;                              // 空行分隔头部和正文
    return oss.str();
}

void HttpResponse::reset() {
    status_code_ = 200;
    headers_.clear();
    body_.clear();
}

std::string HttpResponse::reasonPhrase() const {
    switch (status_code_) {
        case 200: return "OK";
        case 303: return "See Other";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 404: return "Not Found";
        case 411: return "Length Required";
        case 413: return "Request Entity Too Large";
        case 500: return "Internal Server Error";
        case 501: return "Not Implemented";
        default: return "Unknown";
    }
}
