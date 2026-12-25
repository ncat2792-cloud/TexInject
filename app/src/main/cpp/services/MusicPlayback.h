#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace infinite {

class MusicPlayback {
public:
    enum class State { Idle, Running, Finished, Cancelled, Failed };
    struct Scope {
        uint64_t world;
        uint64_t connection;
        uint64_t authorization;
        bool operator==(const Scope&) const = default;
    };
    struct Point {
        uint64_t tick;
        std::string command;
    };
    struct Status {
        State state;
        uint64_t sequence;
        size_t submitted;
        size_t total;
        uint64_t elapsedTicks;
        uint64_t durationTicks;
        std::string error;
    };
    using Send = std::function<bool(std::span<const std::string> commands, std::string_view uuid,
        const std::function<bool(size_t, const std::function<void()>&)>& submit)>;
    static const char* name(State state);
    uint64_t start(Scope scope, uint64_t startTick, std::vector<Point> points, uint64_t durationTicks);
    void advance(std::optional<Scope> current, bool admitted, uint64_t updateTick, const Send& send);
    void cancel();
    void reset();
    Status status() const;
    bool busy() const;

private:
    void finish(State next, std::string reason);
    mutable std::mutex mutex;
    State state = State::Idle;
    uint64_t sequence = 0;
    uint64_t startUpdate = 0;
    uint64_t durationTicks = 0;
    uint64_t elapsedTicks = 0;
    size_t submitted = 0;
    std::optional<Scope> scope;
    std::vector<Point> points;
    std::string error;
};

}
