#pragma once

#include "WorldSession.h"
#include "core/Json.h"
#include <array>
#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>

namespace infinite::game {

class CameraSnapshot {
public:
    explicit CameraSnapshot(WorldSession& worlds) : worlds(worlds) {}
    std::function<float(uint64_t)> rollAngle;
    struct Targets {
        uintptr_t setup = 0, caller = 0, copy = 0;
        uintptr_t primaryRead = 0, secondaryCallsite = 0, secondaryRead = 0, overrideGlobalSlot = 0;
    };
    static Targets resolve(Signatures& signatures);
    void install(Signatures& signatures, HookManager& hooks);
    bool ready() const { return installed.load(std::memory_order_acquire); }
    bool rollReady() const { return rollInstalled.load(std::memory_order_acquire); }
    Json position(uint64_t worldRevision) const;
    struct View {
        std::array<float, 3> eye;
        std::array<float, 16> matrix;
        std::array<float, 3> right{};
        std::array<float, 3> up{};
        std::array<float, 3> forward{};
    };
    std::optional<View> frame(uint64_t worldRevision) const;
    std::optional<View> snapshot(uint64_t worldRevision) const;
    std::optional<View> presentedView(uint64_t revision);
    bool projectionRequested() const;
    void present(const View& view, uint64_t revision, uint64_t frame, int width, int height);
    void pause();
    Json projection(uint64_t revision);
    void setup(void* state, void* context, float partialTick, uintptr_t caller);
    void copied(uintptr_t state, uintptr_t context);
    void onPrimaryRead(uintptr_t state, uintptr_t context, uintptr_t& componentReg);
    void onSecondaryRead(uintptr_t ownerReg, uintptr_t receiverReg, uintptr_t sp, uintptr_t& readReg);

private:
    using Clock = std::chrono::steady_clock;
    struct Sample {
        View view;
        std::thread::id renderer;
        uint64_t worldRevision;
        Clock::time_point time;
    };
    bool currentWorld(uint64_t worldRevision) const;
    bool normalContext(const void* context) const;
    WorldSession& worlds;
    Targets targets{};
    void* original = nullptr;
    std::atomic<bool> installed{false};
    std::atomic<bool> rollInstalled{false};
    mutable std::mutex mutex;
    std::optional<Sample> latest;
    struct Projection {
        View view;
        uint64_t revision, frame;
        int width, height;
        Clock::time_point time;
    };
    std::optional<Projection> presented;
    std::atomic<Clock::time_point> requestedUntil{};
};

}
