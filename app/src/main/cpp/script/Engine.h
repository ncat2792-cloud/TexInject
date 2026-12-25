#pragma once

#include "Value.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>

namespace infinite::script {

class Engine {
public:
    using Host = std::function<Value(const Value&)>;
    Engine(Host host, std::function<bool()> authorized);
    std::string execute(const std::string& source, const std::string& filename);
    void stop();
    bool interrupted() const;
    void wait(std::chrono::milliseconds delay);
    void beginTurn();
    Host host;
    bool exited = false;

private:
    std::function<bool()> authorized;
    std::atomic<bool> stopped{false};
    std::mutex mutex;
    std::condition_variable wake;
    std::chrono::steady_clock::time_point deadline;
};

}
