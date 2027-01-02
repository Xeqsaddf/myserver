#include "HttpResponse.h"

#include <sstream>   // string stream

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

    // status line
    oss << "HTTP/1.1 " << status_code_ << " " << reasonPhrase() << "\r\n";

    // header fields
    for (const auto& header : headers_) {
        // skip caller-set Content-Length so it does not conflict with the actual length below
        if (header.first == "Content-Length") continue;
        oss << header.first << ": " << header.second << "\r\n";
    }

    oss << "Content-Length: " << body_.size() << "\r\n"; // explicit body length
    oss << "Connection: close\r\n";                      // one request per connection
    oss << "\r\n" << body_;                              // blank line separates headers and body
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
