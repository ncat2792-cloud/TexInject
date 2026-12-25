#pragma once

#include "core/Json.h"
#include "platform/auth/Session.h"
#include "platform/net/HttpClient.h"
#include <functional>
#include <mutex>
#include <string>

namespace infinite::web {

class WebDocuments {
public:
    using UrlResolver = std::function<std::string(const std::function<void()>&)>;

    WebDocuments(auth::Session& session, UrlResolver resolveUrl)
        : session(session), resolveUrl(std::move(resolveUrl)) {}
    Json probe();
    Json document(const cJSON* request);
    Json openMusic();
    void closeMusic(const std::string& ticket);
    Json musicRequest(const cJSON* request);
private:
    Json request(const cJSON* arguments, const net::RequestOptions& options, const std::function<void()>& checkpoint,
        const std::string& method = "GET", const std::string& body = {});
    auth::Session& session;
    UrlResolver resolveUrl;
    net::HttpClient http;
    std::mutex musicState;
    uint64_t musicRevision = 0;
    uint64_t musicGeneration = 0;
    bool musicOpen = false;
};

}
