#pragma once

#include "FeatureRegistry.h"
#include "services/ContainerEsp.h"
#include <atomic>
#include <unordered_map>

namespace infinite::game {

class ContainerEspFeature {
public:
    static Feature descriptor();

private:
    static bool ready(const Startup& game);
    static void tick(Startup& game, void* client);
    static void render(Startup& game, const FeatureRender& frame);
    static void reset(Startup& game, FeatureReset reason);
    std::unordered_map<const void*, ContainerEsp::Kind>& prepareCache();

    ContainerEsp service;
    std::atomic<uint64_t> cacheGeneration{1};
    uint64_t seenCacheGeneration = 0;
    std::unordered_map<const void*, ContainerEsp::Kind> legacyCache;
};

}
