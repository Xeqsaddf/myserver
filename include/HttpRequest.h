// HTTP request header
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>

class HttpRequest {
public:
    enum class Method {
        kGet, kPost, kHead, kPut, kDelete, kTrace, kOptions, kConnect, kPatch, kUnknown
    };

    enum class ParseState {
        kRequestLine,
        kHeaders,
        kBody,
        kFinish
    };

    enum class ParseResult {
        kOk,                // A complete request was parsed
        kIncomplete,        // Not enough data yet, wait for the next read
        kError,             // Malformed request
        kTooLarge           // Declared body length exceeds the limit
    };

    HttpRequest();

    // 恢复初始状态，归还内存池时调用
    void reset();

    // 增量解析，buffer 用于保存连接建立起收到的全部字节
    ParseResult parse(const std::string& buffer);

    // 返回请求体解析后的键值对
    const std::unordered_map<std::string, std::string>& getFormParams() const;

    // 将枚举方法转换为 string，作为查找路由表的key
    std::string getMethodString() const;

    // 返回 path_ 的引用
    const std::string& getPath() const;

private:
    // 判断缓冲区从 parse_offset_ 开始是否有完整一行
    bool nextLine(const std::string& buffer, std::string_view& line);

    // 解析请求行
    bool parseRequestLine(std::string_view line);

    // 解析一行请求头
    bool parseHeaderLine(std::string_view line);

    // 根据 Content-Length 解析请求体
    ParseResult parseBody(const std::string& buffer);

    // 解析 POST 表单数据
    void parseFormParams();

    Method method_;
    std::string path_;
    std::string version_;
    std::unordered_map<std::string, std::string> headers_;
    std::string body_;
    std::unordered_map<std::string, std::string> form_params_;

    ParseState state_;
    std::size_t parse_offset_;
    std::size_t content_length_;
    bool has_content_length_;
};
