#include "HttpRequest.h"

#include <cctype>
#include <string_view>
#include <utility>

namespace {
    // 请求体允许的最大字节数
    constexpr std::size_t kMaxBodyBytes = 1024 * 1024;

    // 解码 application/x-www-form-urlencoded 的一个分量
    // '+' 转成空格，%XX 转成对应字节，非法转义原样保留
    std::string urlDecode(std::string_view input) {
        const auto hexValue = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };

        std::string output;
        output.reserve(input.size());
        for (std::size_t i = 0; i < input.size(); ++i) {
            const char c = input[i];
            if (c == '+') {
                output.push_back(' ');
                continue;
            }
            if (c == '%' && i + 2 < input.size()) {
                const int high = hexValue(input[i + 1]);
                const int low = hexValue(input[i + 2]);
                if (high >= 0 && low >= 0) {
                    output.push_back(static_cast<char>((high << 4) | low));
                    i += 2;
                    continue;
                }
            }
            output.push_back(c);
        }
        return output;
    }
}  // namespace

HttpRequest::HttpRequest() { reset(); }

void HttpRequest::reset() {
    method_ = Method::kUnknown;
    path_.clear();
    version_.clear();
    headers_.clear();
    body_.clear();
    form_params_.clear();

    state_ = ParseState::kRequestLine;
    parse_offset_ = 0;
    content_length_ = 0;
    has_content_length_ = false;
}

HttpRequest::ParseResult HttpRequest::parse(const std::string& buffer) {
    while (true) {
        switch (state_) {
            case ParseState::kRequestLine: {
                std::string_view line;
                if (!nextLine(buffer, line)) {
                    return ParseResult::kIncomplete;
                }
                if (!parseRequestLine(line)) {
                    return ParseResult::kError;
                }
                state_ = ParseState::kHeaders;
                break;
            }

            case ParseState::kHeaders: {
                std::string_view line;
                if (!nextLine(buffer, line)) {
                    return ParseResult::kIncomplete;
                }
                if (line.empty()) {
                    state_ = ParseState::kBody;
                    break;
                }
                if (!parseHeaderLine(line)) {
                    return ParseResult::kError;
                }
                break;
            }

            case ParseState::kBody:
                return parseBody(buffer);

            case ParseState::kFinish:
                return ParseResult::kOk;
        }
    }
}

bool HttpRequest::nextLine(const std::string& buffer, std::string_view& line) {
    // 从 parse_offset_ 位置开始找下一个 \n
    const std::size_t newline = buffer.find('\n', parse_offset_);
    if (newline == std::string::npos) {
        return false;
    }

    // 去掉 \r
    std::size_t end = newline;
    if (end > parse_offset_ && buffer[end - 1] == '\r') {
        --end;
    }

    // 从 buffer[parse_offset_] 开始读 end - parse_offset_ 个字符
    line = std::string_view(buffer.data() + parse_offset_, end - parse_offset_);
    parse_offset_ = newline + 1; // 更新 parse_offset 指向下一行的开始
    return true;
}

bool HttpRequest::parseRequestLine(std::string_view line) {
    std::string_view tokens[3];
    std::size_t count = 0;
    std::size_t i = 0;

    // 按空白切分，必须正好三段：方法、路径、版本
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
        }
        if (i >= line.size()) {
            break;
        }

        const std::size_t start = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t') {
            ++i;
        }
        if (count < 3) {
            tokens[count] = line.substr(start, i - start);
        }
        ++count;
    }

    if (count != 3) {
        return false;
    }

    if (tokens[0] == "GET") {
        method_ = Method::kGet;
    } else if (tokens[0] == "POST") {
        method_ = Method::kPost;
    } else {
        method_ = Method::kUnknown;
    }

    path_.assign(tokens[1].data(), tokens[1].size());
    version_.assign(tokens[2].data(), tokens[2].size());

    if (version_ != "HTTP/1.0" && version_ != "HTTP/1.1") {
        return false;
    }
    return true;
}

bool HttpRequest::parseHeaderLine(std::string_view line) {
    // 行首不允许空白
    if (line.empty() || line.front() == ' ' || line.front() == '\t') {
        return false;
    }

    const std::size_t colon = line.find(':');
    if (colon == std::string_view::npos || colon == 0) {
        return false;
    }
    // 冒号前不允许空白
    if (line[colon - 1] == ' ' || line[colon - 1] == '\t') {
        return false;
    }

    std::string key(line.substr(0, colon));
    for (char& c : key) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }

    // 去掉值前后的空白
    std::size_t value_start = colon + 1;
    while (value_start < line.size() &&
           (line[value_start] == ' ' || line[value_start] == '\t')) {
        ++value_start;
    }
    std::size_t value_end = line.size();
    while (value_end > value_start &&
           (line[value_end - 1] == ' ' || line[value_end - 1] == '\t')) {
        --value_end;
    }

    std::string value(line.substr(value_start, value_end - value_start));

    // 重复的 Content-Length 只在值不同时拒绝
    if (key == "content-length") {
        auto existing = headers_.find(key);
        if (existing != headers_.end() && existing->second != value) {
            return false;
        }
    }

    headers_[key] = std::move(value);
    return true;
}

HttpRequest::ParseResult HttpRequest::parseBody(const std::string& buffer) {
    // 不支持 Transfer-Encoding，存在时无法按 Content-Length 确定边界
    if (headers_.find("transfer-encoding") != headers_.end()) {
        return ParseResult::kError;
    }

    if (!has_content_length_) {
        auto it = headers_.find("content-length");
        if (it == headers_.end()) {
            // POST 必须有 Content-Length，其余方法按无 body 处理
            if (method_ == Method::kPost) {
                return ParseResult::kError;
            }
            state_ = ParseState::kFinish;
            return ParseResult::kOk;
        }

        const std::string& raw_length = it->second;
        if (raw_length.empty() || raw_length.size() > 10) {
            return ParseResult::kError;
        }

        std::size_t length = 0;
        for (char c : raw_length) {
            if (c < '0' || c > '9') {
                return ParseResult::kError;
            }
            length = length * 10 + static_cast<std::size_t>(c - '0');
        }
        if (length > kMaxBodyBytes) {
            return ParseResult::kTooLarge;
        }

        content_length_ = length;
        has_content_length_ = true;
    }

    const std::size_t available = buffer.size() - parse_offset_;
    if (available < content_length_) {
        return ParseResult::kIncomplete;
    }

    if (content_length_ > 0) {
        body_.assign(buffer.data() + parse_offset_, content_length_);
    } else {
        body_.clear();
    }
    parse_offset_ += content_length_;
    state_ = ParseState::kFinish;

    if (method_ == Method::kPost) {
        parseFormParams();
    }
    return ParseResult::kOk;
}

void HttpRequest::parseFormParams() {
    form_params_.clear();

    std::size_t pos = 0;
    while (pos < body_.size()) {
        const std::size_t amp = body_.find('&', pos);
        const std::size_t end = (amp == std::string::npos) ? body_.size() : amp;
        const std::string_view pair(body_.data() + pos, end - pos);
        const std::size_t eq = pair.find('=');
        if (eq != std::string_view::npos) {
            form_params_[urlDecode(pair.substr(0, eq))] =
                urlDecode(pair.substr(eq + 1));
        }
        if (amp == std::string::npos) {
            break;
        }
        pos = amp + 1;
    }
}

const std::unordered_map<std::string, std::string>& HttpRequest::getFormParams() const {
    return form_params_;
}

std::string HttpRequest::getMethodString() const {
    switch (method_) {
        case Method::kGet: return "GET";
        case Method::kPost: return "POST";
        default: return "UNKNOWN";
    }
}

const std::string& HttpRequest::getPath() const {
    return path_;
}
