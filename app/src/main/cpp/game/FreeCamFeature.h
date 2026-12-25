#pragma once

#include "FeatureRegistry.h"
#include <array>
#include <atomic>
#include <cstdint>

namespace infinite::game {

class Signatures;
class Startup;

class FreeCamFeature {
public:
    void install(Signatures& signatures);
    bool nativeReady() const { return installed.load(std::memory_order_acquire); }
    static Feature descriptor();

private:
    struct Targets {
        uintptr_t clientTable = 0;
        uintptr_t optionsTable = 0;
        uintptr_t getState = 0;
        uintptr_t getOptions = 0;
        uintptr_t hasRotation = 0;
        uintptr_t getRotation = 0;
        uintptr_t getPerspective = 0;
        uintptr_t setPerspective = 0;
        uintptr_t depart = 0;
        uintptr_t clearMode = 0;
        uintptr_t restoreRotation = 0;
        uintptr_t setPosOverride = 0;
        uintptr_t setPosCurrent = 0;
        uintptr_t setPosPrevious = 0;
        uintptr_t enablePosOverride = 0;
        uintptr_t disablePosOverride = 0;
    };
    struct Lease {
        bool valid = false;
        bool modeOwned = false;
        bool viewOwned = false;
        bool positionOwned = false;
        uint64_t world = 0;
        int32_t previousView = 0;
        void* actor = nullptr;
        void* client = nullptr;
        void* state = nullptr;
        void* options = nullptr;
        std::array<float, 3> position{};
    };
    enum class Ownership { Owned, ModeCleared, Displaced };

    static bool ready(const Startup& game);
    bool resolveContext(void* client, void*& state, void*& options) const;
    Ownership checkOwnership(uint64_t world, void* actor, void* client, void* state, void* options) const;
    bool startLease(Startup& game, uint64_t world, void* actor, void* client);
    void restoreLease(uint64_t world, void* actor, void* client);
    void retireLease();
    void applyPosition(void* state, const std::array<float, 3>& position);
    void tick(Startup& game, void* gameObject);
    void reset(Startup& game, FeatureReset reason);

    Targets targets{};
    Lease lease{};
    std::atomic<bool> installed{false};
};

}
