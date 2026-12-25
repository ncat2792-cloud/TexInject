#pragma once

#include "HookManager.h"
#include "Signatures.h"
#include "core/Json.h"
#include <atomic>
#include <chrono>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <vector>

namespace infinite::game {

/** Process-owned MinecraftGame update entry shared by native services. */
class GameUpdate {
public:
    using Callback = std::function<void(void*)>;
    void install(Signatures& signatures, HookManager& hooks);
    void observe(Callback before, Callback after);
    Json read(std::function<Json(void*)> capture, std::chrono::milliseconds timeout);
    Json write(std::function<Json(void*)> operation, std::chrono::milliseconds timeout);
    void dispatch(void* game);
    Json status() const;
    uint64_t tick() const { return updates.load(std::memory_order_relaxed); }
    static bool active();

private:
    struct Observer { Callback before, after; };
    struct Request {
        enum class State { Queued, Running, Cancelled };
        std::packaged_task<Json(void*)> capture;
        std::chrono::steady_clock::time_point deadline;
        std::atomic<State> state{State::Queued};
    };
    Json submit(std::function<Json(void*)> operation, std::chrono::milliseconds timeout, bool completeStarted);
    std::shared_ptr<const std::vector<Observer>> observers = std::make_shared<const std::vector<Observer>>();
    std::mutex registration, queue;
    std::deque<std::shared_ptr<Request>> pending;
    void* original = nullptr;
    uintptr_t bindItemRegistry = 0;
    uintptr_t unbindItemRegistry = 0;
    std::atomic<bool> installed{false};
    std::atomic<uint64_t> updates{0};
};

}
