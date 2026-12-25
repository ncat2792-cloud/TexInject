#pragma once

#include "EngineTypes.h"
#include "Signatures.h"
#include <atomic>

namespace infinite::game {

// Borrowed results are used only inside the native callback that owns the game.
class GameClient {
public:
    void install(Signatures& signatures);
    bool ready() const { return installed.load(std::memory_order_acquire); }
    void* primary(void* game) const;
    void* player(void* client) const;
    void* level(void* client) const;

private:
    std::atomic<bool> installed{false};
    uintptr_t primaryTreeOffset = 0;
    uintptr_t localPlayer = 0;
    uintptr_t nativeLevel = 0;
};

}
