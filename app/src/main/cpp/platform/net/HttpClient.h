#pragma once

#include <map>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include <chrono>

namespace infinite::net {

struct Url {
    std::string scheme;
    std::string host;
    std::string authority;
    std::string port;
    std::string path;
};

Url parseUrl(const std::string& text);
std::string redirect(const Url& from, const std::string& location);

struct Response {
    int status;
    std::map<std::string, std::string> headers;
    std::string body;
    std::vector<std::string> cookies;
};

struct RequestOptions {
    std::map<std::string, std::string> headers;
    bool followRedirects = true;
    bool requireHttps = false;
    bool readBody = true;
    size_t maximumBodySize = 0;
    std::chrono::milliseconds readTimeout = std::chrono::seconds(30);
};

class HttpClient {
public:
    using Sink = std::function<void(std::string_view, int64_t)>;
    Response get(const std::string& url) const;
    Response get(const std::string& url, const RequestOptions& options, const std::function<void()>& checkpoint = {}) const;
    Response post(const std::string& url, const std::string& body) const;
    Response post(const std::string& url, const std::string& body, const RequestOptions& options,
        const std::function<void()>& checkpoint = {}) const;
    Response download(const std::string& url, const Sink& sink, const std::function<void()>& checkpoint) const;

private:
    Response request(std::string method, std::string url, std::string body,
        const Sink& sink = {}, const std::function<void()>& checkpoint = {}, const RequestOptions& options = {}) const;
};

std::string urlEncode(const std::string& value);

}
