#pragma once

#include "core/Json.h"
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <thread>

namespace infinite {

/** One outstanding query per document owner, with legacy single-consumption results. */
class ScriptQueries {
public:
    using Time = std::chrono::steady_clock::time_point;
    using Clock = std::function<Time()>;
    explicit ScriptQueries(Clock clock = std::chrono::steady_clock::now);
    ~ScriptQueries();
    std::string start(const std::string& owner, const std::string& document, std::function<Json()> read);
    Json take(const std::string& owner, const std::string& document, const std::string& ticket);
    void close(const std::string& owner);

private:
    struct Request {
        std::string document, ticket;
        Json result{nullptr, cJSON_Delete};
        Time expires;
    };
    struct Work {
        std::string owner;
        std::shared_ptr<Request> request;
        std::function<Json()> read;
    };
    void run();
    Clock clock;
    std::mutex mutex;
    std::condition_variable available;
    bool stopping = false;
    std::map<std::string, std::shared_ptr<Request>> active;
    std::deque<Work> waiting;
    std::thread worker;
};

}
