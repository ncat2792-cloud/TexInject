#include "MusicCover.h"
#include "platform/net/HttpClient.h"
#include <chrono>

namespace infinite::web {

Json MusicCover::select(std::string address) {
    auto authorized = session.resourceGeneration();
    std::lock_guard lock(state);
    url = std::move(address);
    generation = authorized;
    ++revision;
    auto result = object();
    setString(result.get(), "ticket", std::to_string(revision));
    return result;
}

void MusicCover::cancel() {
    std::lock_guard lock(state);
    ++revision;
    url.clear();
}

Json MusicCover::fetch(const std::string& ticket) {
    uint64_t selected;
    uint64_t authorized;
    std::string address;
    {
        std::lock_guard lock(state);
        if (ticket != std::to_string(revision)) throw Error("cancelled", "歌曲已切换");
        selected = revision;
        authorized = generation;
        address = url;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    auto checkpoint = [&] {
        session.publishResources(authorized, [] {});
        std::lock_guard lock(state);
        if (revision != selected) throw Error("cancelled", "歌曲已切换");
        if (std::chrono::steady_clock::now() >= deadline) throw Error("network_timeout", "封面请求超时");
    };
    checkpoint();
    net::RequestOptions options;
    options.followRedirects = false;
    options.maximumBodySize = 8 * 1024 * 1024;
    options.readTimeout = std::chrono::seconds(8);
    options.headers = {{"Accept", "image/*"}, {"Cache-Control", "no-cache"}};
    net::HttpClient http;
    for (int hop = 0; hop <= 5; ++hop) {
        auto target = net::parseUrl(address);
        auto reply = http.get(address, options, checkpoint);
        if (reply.status == 301 || reply.status == 302 || reply.status == 303 || reply.status == 307 || reply.status == 308) {
            auto location = reply.headers.find("location");
            if (location == reply.headers.end() || hop == 5) throw Error("http_redirect", "封面重定向失败");
            address = net::redirect(target, location->second);
            if (target.scheme == "https" && net::parseUrl(address).scheme != "https") {
                throw Error("http_redirect", "封面重定向失败");
            }
            continue;
        }
        if (reply.status != 200) throw Error("http_status", "封面下载失败");
        auto result = object();
        setString(result.get(), "body", crypto::base64(reply.body));
        checkpoint();
        return result;
    }
    throw Error("http_redirect", "封面重定向失败");
}

}
