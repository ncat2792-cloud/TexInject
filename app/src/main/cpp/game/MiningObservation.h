#pragma once

#include "EngineTypes.h"
#include <atomic>
#include <chrono>
#include <optional>
#include <functional>

namespace infinite::game {

class HookManager;
class Signatures;

class MiningObservation {
public:
    struct Position { int32_t x, y, z; bool operator==(const Position&) const = default; };
    struct Pulse {
        uint64_t world;
        uintptr_t mode;
        Position position;
        uint8_t face;
        std::chrono::steady_clock::time_point at;
    };
    struct Sample { uintptr_t mode; std::optional<Pulse> pulse; };
    void install(Signatures& signatures, HookManager& hooks);
    bool ready() const { return installed.load(std::memory_order_acquire); }
    void beginFrame(uint64_t world);
    void beginInput(void* game);
    void endInput();
    void endFrame();
    void continued(const void* mode, const Position& position, uint8_t face);
    void stopped(const void* mode);
    Sample sample(uint64_t world, void* player) const;
    std::function<bool(void* game, void* mode, const Position&, uint8_t)> intercept;
    bool starting(void* mode, const Position& position, uint8_t face, bool& destroyed);

private:
    std::atomic<bool> installed{false};
    std::optional<Pulse> pulse;
    uintptr_t gameMode = 0;
    void* originalStart = nullptr;
};

}
