#pragma once

#include "HookManager.h"
#include "Signatures.h"
#include <atomic>
#include <functional>

namespace infinite::game {

class WorldRender {
public:
    void install(Signatures& signatures, HookManager& hooks);
    void* dispatch(void* renderer, void* context, void* frame);
    bool ready() const { return installed.load(std::memory_order_acquire); }
    std::function<void()> beforeDraw;
    std::function<void()> afterDraw;
    uint64_t completedFrames() const { return frames.load(std::memory_order_acquire); }

private:
    void* original = nullptr;
    std::atomic<uint64_t> frames{0};
    std::atomic<bool> installed{false};
};

}
