#pragma once

#include "FeatureRegistry.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <unordered_map>

namespace infinite::game {

class Signatures;
class Startup;

class DynamicLightFeature {
public:
    void install(Signatures& signatures);
    bool nativeReady() const { return installed.load(std::memory_order_acquire); }
    static Feature descriptor();

private:
    struct BlockPos {
        int32_t x = 0;
        int32_t y = 0;
        int32_t z = 0;
        bool operator==(const BlockPos&) const = default;
    };
    static_assert(sizeof(BlockPos) == 12);

    struct PointerVector {
        void** begin = nullptr;
        void** end = nullptr;
        void** capacity = nullptr;
    };
    static_assert(sizeof(PointerVector) == 24);

    struct Targets {
        uintptr_t getLevel = 0;
        uintptr_t getBlockPalette = 0;
        uintptr_t applyClientBlock = 0;
    };
    struct PaletteCache {
        void* palette = nullptr;
        void** begin = nullptr;
        void** end = nullptr;
        uint64_t world = 0;
        size_t cursor = 0;
        size_t mapped = 0;
        bool complete = false;
        std::array<void*, 16> lightStates{};
        std::unordered_map<const void*, bool> airCache;

        void reset() {
            palette = nullptr;
            begin = end = nullptr;
            world = 0;
            cursor = mapped = 0;
            complete = false;
            lightStates.fill(nullptr);
            airCache.clear();
        }
    };
    struct PlacedLight {
        bool active = false;
        BlockPos position{};
        void* originalBlock = nullptr;
        void* lightBlock = nullptr;
        void* region = nullptr;
        void* palette = nullptr;
        uint64_t world = 0;
        std::chrono::steady_clock::time_point lastApply{};

        void reset() { *this = {}; }
    };

    static bool ready(const Startup& game);
    static int lightSourceLevel(const Startup& game, void* player);
    bool scanPalette(void* palette, uint64_t world, int neededLevel);
    bool isAir(const void* block);
    bool applyBlock(void* region, uintptr_t getBlock, const BlockPos& pos, void* block) const;
    void restore(void* region, uintptr_t getBlock, void* palette, uint64_t world);
    bool chooseAirPosition(void* region, uintptr_t getBlock, void* palette,
        const std::array<float, 3>& feet, BlockPos& outPos, void*& outOriginal);
    void tick(Startup& game, void* gameObject);
    void reset(Startup& game, FeatureReset reason);

    Targets targets{};
    PaletteCache cache{};
    PlacedLight placed{};
    std::chrono::steady_clock::time_point lastPrewarm{};
    std::atomic<bool> installed{false};
};

}
