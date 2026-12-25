#include "WebDocuments.h"
#include "platform/crypto/Crypto.h"

namespace infinite::web {

Json WebDocuments::probe() {
    const auto generation = session.resourceGeneration();
    auto checkpoint = [&] { session.publishResources(generation, [] {}); };
    auto url = resolveUrl(checkpoint);
    auto first = url.find_first_not_of(" \t\r\n");
    url = first == std::string::npos ? "" : url.substr(first, url.find_last_not_of(" \t\r\n") - first + 1);
    if (url.empty()) throw Error("web_disabled", "当前版本不启用远程 WebUI");
    net::RequestOptions options;
    options.requireHttps = true;
    options.readBody = false;
    options.readTimeout = std::chrono::seconds(10);
    auto reply = http.get(url, options, checkpoint);
    if (reply.status < 200 || reply.status >= 300) throw Error("web_probe", "WebUI 预检失败");
    checkpoint();
    auto result = object();
    setString(result.get(), "url", url);
    return result;
}

Json WebDocuments::document(const cJSON* request) {
    net::RequestOptions options;
    options.followRedirects = false;
    options.requireHttps = true;
    options.maximumBodySize = 4 * 1024 * 1024;
    options.readTimeout = std::chrono::seconds(10);
    const auto generation = session.resourceGeneration();
    return this->request(request, options, [&] { session.publishResources(generation, [] {}); });
}

Json WebDocuments::openMusic() {
    const auto generation = session.resourceGeneration();
    std::lock_guard lock(musicState);
    musicOpen = true;
    musicGeneration = generation;
    auto result = object();
    setString(result.get(), "ticket", std::to_string(++musicRevision));
    return result;
}

void WebDocuments::closeMusic(const std::string& ticket) {
    std::lock_guard lock(musicState);
    if (ticket == std::to_string(musicRevision)) musicOpen = false;
}

Json WebDocuments::musicRequest(const cJSON* arguments) {
    const auto ticket = stringField(arguments, "ticket");
    uint64_t generation;
    {
        std::lock_guard lock(musicState);
        generation = musicGeneration;
    }
    auto checkpoint = [&] {
        session.publishResources(generation, [] {});
        std::lock_guard lock(musicState);
        if (!musicOpen || ticket != std::to_string(musicRevision)) throw Error("cancelled", "音乐窗口已关闭");
    };
    checkpoint();
    net::RequestOptions options;
    options.followRedirects = false;
    options.readTimeout = std::chrono::seconds(10);
    const cJSON* methodField = cJSON_GetObjectItemCaseSensitive(arguments, "method");
    const std::string method = methodField ? stringField(arguments, "method") : "GET";
    if (method != "GET" && method != "POST") throw Error("invalid_argument", "音乐请求方法仅支持 GET 和 POST");
    options.followRedirects = method == "POST";
    std::string body;
    if (method == "POST") {
        constexpr size_t maximumBodyBytes = 4U * 1024U * 1024U;
        body = crypto::decode64(stringField(arguments, "bodyBase64"));
        if (body.size() > maximumBodyBytes) throw Error("invalid_argument", "音乐请求体超过 4 MiB 限制");
    }
    return request(arguments, options, checkpoint, method, body);
}

Json WebDocuments::request(const cJSON* arguments, const net::RequestOptions& configuration, const std::function<void()>& checkpoint,
    const std::string& method, const std::string& body) {
    auto options = configuration;
    const auto url = stringField(arguments, "url");
    const auto* headers = cJSON_GetObjectItemCaseSensitive(arguments, "headers");
    if (!cJSON_IsObject(headers)) throw Error("invalid_argument", "WebUI 请求头必须为对象");
    for (const auto* item = headers->child; item; item = item->next) {
        options.headers[item->string] = stringField(headers, item->string);
    }
    auto reply = method == "POST" ? http.post(url, body, options, checkpoint) : http.get(url, options, checkpoint);
    checkpoint();
    auto result = object();
    cJSON_AddNumberToObject(result.get(), "status", reply.status);
    setString(result.get(), "contentType", reply.headers["content-type"]);
    setString(result.get(), "csp", reply.headers["content-security-policy"]);
    setString(result.get(), "location", reply.headers["location"]);
    if (!reply.headers["location"].empty()) {
        setString(result.get(), "redirect", net::redirect(net::parseUrl(url), reply.headers["location"]));
    }
    setString(result.get(), "body", crypto::base64(reply.body));
    auto* cookies = cJSON_AddArrayToObject(result.get(), "cookies");
    for (const auto& cookie : reply.cookies) cJSON_AddItemToArray(cookies, cJSON_CreateString(cookie.c_str()));
    auto* responseHeaders = cJSON_AddObjectToObject(result.get(), "headers");
    for (const auto& [name, value] : reply.headers) setString(responseHeaders, name.c_str(), value);
    return result;
}

}
