#include "HttpClient.h"
#include "Connection.h"
#include "core/Json.h"
#include "infinite_rust_wire.h"

#include <algorithm>
#include <cctype>

namespace infinite::net {
namespace {

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
    return text;
}

std::string copyBytes(const IrBytes& value) {
    if (!value.ptr || value.len == 0) return {};
    return std::string(reinterpret_cast<const char*>(value.ptr), value.len);
}

size_t contentLength(const std::string& text) {
    uint64_t length = 0;
    IrError err{};
    if (!ir_http_parse_content_length(reinterpret_cast<const uint8_t*>(text.data()), text.size(), &length, &err))
        throw Error(err.code, err.message);
    return static_cast<size_t>(length);
}

bool isRedirect(int status) {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

template <typename Read>
void readHead(Read& read, std::string& buffered, Response& response) {
    for (;;) {
        struct HeadGuard {
            IrHttpHead raw{};
            ~HeadGuard() { ir_http_head_free(&raw); }
        } guard;
        IrError err{};
        const IrHttpParseStatus st = ir_http_parse_head(
            reinterpret_cast<const uint8_t*>(buffered.data()), buffered.size(), &guard.raw, &err);
        if (st == IR_HTTP_ERROR) throw Error(err.code, err.message);
        if (st == IR_HTTP_NEED_MORE) {
            const std::string next = read();
            if (next.empty()) throw Error("http_truncated", "服务器响应未接收完整");
            buffered += next;
            continue;
        }
        response.status = guard.raw.status;
        response.headers.clear();
        response.cookies.clear();
        for (size_t i = 0; i < guard.raw.headers_len; ++i) {
            response.headers.emplace(copyBytes(guard.raw.headers_ptr[i].name),
                                     copyBytes(guard.raw.headers_ptr[i].value));
        }
        for (size_t i = 0; i < guard.raw.cookies_len; ++i) {
            response.cookies.push_back(copyBytes(guard.raw.cookies_ptr[i]));
        }
        buffered.erase(0, guard.raw.consumed);
        if (response.status < 100 || response.status >= 200) return;
    }
}

template <typename Read, typename Deliver>
void readChunked(Read& read, std::string& buffered, Deliver& deliver) {
    const auto require = [&](size_t size) {
        while (buffered.size() < size) {
            const std::string next = read();
            if (next.empty()) throw Error("http_truncated", "服务器响应未接收完整");
            buffered += next;
        }
    };
    for (;;) {
        uint64_t chunkSize = 0;
        size_t consumed = 0;
        IrError err{};
        IrHttpParseStatus st = IR_HTTP_NEED_MORE;
        while ((st = ir_http_parse_chunk_size(reinterpret_cast<const uint8_t*>(buffered.data()),
                    buffered.size(), &chunkSize, &consumed, &err)) == IR_HTTP_NEED_MORE) {
            const std::string next = read();
            if (next.empty()) throw Error("http_truncated", "服务器响应未接收完整");
            buffered += next;
        }
        if (st == IR_HTTP_ERROR) throw Error(err.code, err.message);
        buffered.erase(0, consumed);
        if (chunkSize == 0) {
            size_t trailerBytes = 0;
            while ((st = ir_http_parse_chunk_trailers(reinterpret_cast<const uint8_t*>(buffered.data()),
                        buffered.size(), &trailerBytes, &err)) == IR_HTTP_NEED_MORE) {
                const std::string next = read();
                if (next.empty()) throw Error("http_truncated", "服务器响应未接收完整");
                buffered += next;
            }
            if (st == IR_HTTP_ERROR) throw Error(err.code, err.message);
            buffered.erase(0, trailerBytes);
            return;
        }
        size_t remaining = static_cast<size_t>(chunkSize);
        while (remaining > 0) {
            if (buffered.empty()) require(1);
            const size_t piece = std::min(remaining, buffered.size());
            deliver(std::string_view(buffered).substr(0, piece));
            buffered.erase(0, piece);
            remaining -= piece;
        }
        require(2);
        if (buffered.substr(0, 2) != "\r\n") throw Error("http_format", "HTTP 分块边界错误");
        buffered.erase(0, 2);
    }
}

template <typename Read>
Response receive(Read read, const HttpClient::Sink& sink, size_t maximumBodySize = 0, bool readBody = true) {
    std::string buffered;
    Response response{};
    readHead(read, buffered, response);
    if (!readBody || response.status == 204 || response.status == 304 || isRedirect(response.status)) return response;
    const std::map<std::string, std::string>::const_iterator transfer = response.headers.find("transfer-encoding");
    const std::map<std::string, std::string>::const_iterator length = response.headers.find("content-length");
    const bool chunked = transfer != response.headers.end() && lower(transfer->second) == "chunked";
    const size_t total = (transfer == response.headers.end() && length != response.headers.end())
        ? contentLength(length->second) : 0;
    const auto deliver = [&](std::string_view data) {
        if (!sink) {
            if (maximumBodySize && data.size() > maximumBodySize - response.body.size())
                throw Error("http_body_size", "页面文档超出大小限制");
            response.body.append(data);
        } else if (response.status == 200) {
            const int64_t reported = (length == response.headers.end() || transfer != response.headers.end())
                ? -1 : static_cast<int64_t>(total);
            sink(data, reported);
        }
    };
    if (chunked) {
        readChunked(read, buffered, deliver);
    } else if (length != response.headers.end()) {
        size_t remaining = total;
        while (remaining > 0) {
            if (buffered.empty()) {
                const std::string next = read();
                if (next.empty()) throw Error("http_truncated", "服务器响应未接收完整");
                buffered += next;
            }
            const size_t piece = std::min(remaining, buffered.size());
            deliver(std::string_view(buffered).substr(0, piece));
            buffered.erase(0, piece);
            remaining -= piece;
        }
    } else {
        deliver(buffered);
        for (std::string next; !(next = read()).empty();) deliver(next);
    }
    return response;
}

}

Url parseUrl(const std::string& text) {
    struct UrlGuard {
        IrHttpUrl raw{};
        ~UrlGuard() { ir_http_url_free(&raw); }
    } guard;
    IrError err{};
    if (!ir_http_parse_url(reinterpret_cast<const uint8_t*>(text.data()), text.size(), &guard.raw, &err))
        throw Error(err.code, err.message);
    return Url{
        .scheme = copyBytes(guard.raw.scheme),
        .host = copyBytes(guard.raw.host),
        .authority = copyBytes(guard.raw.authority),
        .port = copyBytes(guard.raw.port),
        .path = copyBytes(guard.raw.path),
    };
}

std::string redirect(const Url& from, const std::string& location) {
    IrBytes next{};
    IrError err{};
    if (!ir_http_redirect(
            reinterpret_cast<const uint8_t*>(from.scheme.data()), from.scheme.size(),
            reinterpret_cast<const uint8_t*>(from.authority.data()), from.authority.size(),
            reinterpret_cast<const uint8_t*>(from.path.data()), from.path.size(),
            reinterpret_cast<const uint8_t*>(location.data()), location.size(),
            &next, &err))
        throw Error(err.code, err.message);
    struct BytesGuard {
        IrBytes bytes;
        ~BytesGuard() { ir_bytes_free(bytes); }
    } guard{next};
    return copyBytes(next);
}

Response HttpClient::get(const std::string& url) const {
    return request("GET", url, {});
}

Response HttpClient::get(const std::string& url, const RequestOptions& options, const std::function<void()>& checkpoint) const {
    return request("GET", url, {}, {}, checkpoint, options);
}

Response HttpClient::post(const std::string& url, const std::string& body) const {
    return request("POST", url, body);
}

Response HttpClient::post(const std::string& url, const std::string& body, const RequestOptions& options,
    const std::function<void()>& checkpoint) const {
    return request("POST", url, body, {}, checkpoint, options);
}

Response HttpClient::download(const std::string& url, const Sink& sink, const std::function<void()>& checkpoint) const {
    return request("GET", url, {}, sink, checkpoint);
}

Response HttpClient::request(std::string method, std::string url, std::string body,
    const Sink& sink, const std::function<void()>& checkpoint, const RequestOptions& options) const {
    std::map<std::string, std::string> headers{{"user-agent", "Infinitecz/4.2.1"}, {"accept", "application/json"}};
    for (const auto& [key, value] : options.headers) {
        if (key.empty() || key.find_first_of("\r\n: \t") != std::string::npos || value.find_first_of("\r\n") != std::string::npos) {
            throw Error("invalid_argument", "HTTP 请求头格式错误");
        }
        const std::string name = lower(key);
        if (name != "host" && name != "connection" && name != "accept-encoding" && name != "content-length") headers[name] = value;
    }
    if (method == "POST" && !headers.contains("content-type")) headers["content-type"] = "application/json";
    for (int redirects = 0; redirects <= 8; ++redirects) {
        const Url target = parseUrl(url);
        if (options.requireHttps && target.scheme != "https") throw Error("invalid_url", "该请求必须使用 HTTPS");
        Connection connection(target, checkpoint);
        std::string payload = method + " " + target.path + " HTTP/1.1\r\nHost: " + target.authority +
            "\r\nAccept-Encoding: identity\r\nConnection: close\r\n";
        for (const auto& [name, value] : headers) payload += name + ": " + value + "\r\n";
        if (method == "POST") payload += "Content-Length: " + std::to_string(body.size()) + "\r\n";
        connection.write(payload + "\r\n" + body);
        Response response = receive([&] { return connection.read(options.readTimeout); }, sink, options.maximumBodySize, options.readBody);
        if (!isRedirect(response.status) || !options.followRedirects) return response;
        const std::map<std::string, std::string>::const_iterator location = response.headers.find("location");
        if (location == response.headers.end()) throw Error("http_redirect", "重定向缺少目标地址");
        std::string next = redirect(target, location->second);
        const Url destination = parseUrl(next);
        if (target.scheme == "https" && destination.scheme != "https") {
            throw Error("http_redirect", "禁止从 HTTPS 重定向降级到非 HTTPS");
        }
        if (destination.scheme != target.scheme || lower(destination.host) != lower(target.host) || destination.port != target.port) {
            headers.erase("cookie");
            headers.erase("authorization");
        }
        url = std::move(next);
        if (response.status == 303 || ((response.status == 301 || response.status == 302) && method == "POST")) {
            method = "GET";
            body.clear();
        }
    }
    throw Error("http_redirect", "重定向次数超出限制");
}

std::string urlEncode(const std::string& value) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string result;
    for (unsigned char c : value) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') result.push_back(static_cast<char>(c));
        else {
            result.push_back('%');
            result.push_back(hex[c >> 4]);
            result.push_back(hex[c & 15]);
        }
    }
    return result;
}

}
