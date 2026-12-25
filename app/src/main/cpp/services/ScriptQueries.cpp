#include "ScriptQueries.h"
#include "platform/crypto/Crypto.h"
#include <algorithm>

namespace infinite {
namespace {

Json state(const char* status) {
    auto result = object();
    setString(result.get(), "status", status);
    return result;
}

std::string ticket() {
    auto bytes = crypto::random(16);
    bytes[6] = static_cast<char>((static_cast<unsigned char>(bytes[6]) & 15) | 0x40);
    bytes[8] = static_cast<char>((static_cast<unsigned char>(bytes[8]) & 63) | 0x80);
    const auto hex = crypto::hex(bytes);
    return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" + hex.substr(12, 4) + "-" + hex.substr(16, 4) + "-" + hex.substr(20);
}

}

ScriptQueries::ScriptQueries(Clock clock) : clock(std::move(clock)), worker([this] { run(); }) {}

ScriptQueries::~ScriptQueries() {
    {
        std::lock_guard lock(mutex);
        stopping = true;
        active.clear();
        waiting.clear();
    }
    available.notify_one();
    worker.join();
}

std::string ScriptQueries::start(const std::string& owner, const std::string& document, std::function<Json()> read) {
    std::lock_guard lock(mutex);
    const auto previous = active.find(owner);
    if (previous != active.end() && (!previous->second->result ||
        (previous->second->document == document && clock() < previous->second->expires))) return "";
    auto request = std::make_shared<Request>();
    request->document = document;
    request->ticket = ticket();
    active[owner] = request;
    waiting.push_back({owner, request, std::move(read)});
    available.notify_one();
    return request->ticket;
}

Json ScriptQueries::take(const std::string& owner, const std::string& document, const std::string& ticket) {
    std::lock_guard lock(mutex);
    const auto found = active.find(owner);
    if (found == active.end() || found->second->document != document || found->second->ticket != ticket)
        return state("unavailable");
    const auto request = found->second;
    if (!request->result) return state("pending");
    active.erase(found);
    return clock() < request->expires ? std::move(request->result) : state("unavailable");
}

void ScriptQueries::close(const std::string& owner) {
    std::lock_guard lock(mutex);
    active.erase(owner);
    std::erase_if(waiting, [&](const Work& work) { return work.owner == owner; });
}

void ScriptQueries::run() {
    for (;;) {
        Work work;
        {
            std::unique_lock lock(mutex);
            available.wait(lock, [&] { return stopping || !waiting.empty(); });
            if (stopping) return;
            work = std::move(waiting.front());
            waiting.pop_front();
            const auto found = active.find(work.owner);
            if (found == active.end() || found->second != work.request) continue;
        }
        Json result = state("done");
        try { cJSON_AddItemToObject(result.get(), "data", work.read().release()); }
        catch (const Error& error) {
            result = state("error");
            setString(result.get(), "error", error.code);
        } catch (const std::exception& error) {
            result = state("error");
            setString(result.get(), "error", "query_failed");
            setString(result.get(), "message", error.what());
        }
        std::lock_guard lock(mutex);
        const auto found = active.find(work.owner);
        if (found != active.end() && found->second == work.request) {
            work.request->result = std::move(result);
            work.request->expires = clock() + std::chrono::seconds(5);
        }
    }
}

}
