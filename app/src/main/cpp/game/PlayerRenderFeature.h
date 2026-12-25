#pragma once

#include "FeatureRegistry.h"
#include <atomic>
#include <cstdint>

namespace infinite::game {

class Signatures;
class Startup;

class PlayerRenderFeature {
public:
    void install(Signatures& signatures);
    void observeOutgoingPacket(Startup& game, const void* packet) const;
    static Feature descriptor();

private:
    static bool ready(const Startup& game);
    std::atomic<uintptr_t> authInputTable{0};
};

}
