// HTTP 响应头文件
#pragma once
#include <string>
#include <unordered_map>

class HttpResponse {
public:
    HttpResponse(int code = 200);

    // 设置状态码，影响状态行和 reasonPhrase
    void setStatusCode(int code);

    // 头部用 unordered_map，同名头部会覆盖而不是追加
    void setHeader(const std::string& name, const std::string& value);

    // 设置正文，序列化时按正文长度生成 Content-Length
    void setBody(const std::string& b);

    // 静态工厂：构造指定状态码和正文的响应
    static HttpResponse makeErrorResponse(int code, const std::string& message);

    // 序列化成完整的 HTTP 响应报文
    std::string toString() const;

    // 对象池归还时调用，恢复默认状态
    void reset();

private:
    // 状态码转原因短语，未覆盖的状态码返回 "Unknown"
    std::string reasonPhrase() const;

    int status_code_;
    std::unordered_map<std::string, std::string> headers_;
    std::string body_;
};
