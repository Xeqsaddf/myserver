#pragma once
#include <string>
#include <unordered_map>

class HttpResponse {
public:
    HttpResponse(int code = 200);
    void reset();

    void setStatusCode(int code);
    void setHeader(const std::string& name, const std::string& value);
    void setBody(const std::string& b);

    static HttpResponse makeErrorResponse(int code, const std::string& message);


    std::string toString() const;

private:
    std::string reasonPhrase() const;

    int status_code_;
    std::unordered_map<std::string, std::string> headers_;
    std::string body_;
};
