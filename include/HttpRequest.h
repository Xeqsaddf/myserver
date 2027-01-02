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

    void reset();

    ParseResult parse(const std::string& buffer);

    const std::unordered_map<std::string, std::string>& getFormParams() const;
    std::string getMethodString() const;
    const std::string& getPath() const;

private:
    bool nextLine(const std::string& buffer, std::string_view& line);

    // parse each part of a request
    bool parseRequestLine(std::string_view line);
    bool parseHeaderLine(std::string_view line);
    ParseResult parseBody(const std::string& buffer);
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
