#pragma once

#include "Signatures.h"
#include "EngineTypes.h"
#include "core/Json.h"
#include <atomic>
#include <optional>

namespace infinite::game {

class PlayerObservation {
public:
    enum class Kind { View, Effects, Perspective, Movement, Mount, FishingFloat, Hud, Mining, ItemUse, InteractionRange, Count };
    void install(Signatures& signatures);
    void install(Kind kind, Signatures& signatures);
    bool ready(Kind kind) const { return installed[static_cast<size_t>(kind)]; }
    bool ready() const;
    bool targetsReady() const { return targetsInstalled.load(std::memory_order_acquire); }
    Json sample(Kind kind, void* player, void* client) const;
    struct FishingFloat { int64_t uid; void* actor; void* dimension; };
    std::optional<FishingFloat> fishingFloat(void* player) const;
    bool controlAllowed(void* client) const;
    std::optional<int32_t> setPerspectiveOverride(void* client, int32_t value) const;

private:
    void installTargets(Signatures& signatures);
    Json targetPosition(void* actor, void* dimension) const;
    const char* hudState(void* client) const;
    Json miningState(void* player) const;
    Json itemUseState(void* player) const;
    std::array<bool, static_cast<size_t>(Kind::Count)> installed{};
    uintptr_t rotation = 0;
    uintptr_t effects = 0;
    uintptr_t options = 0;
    uintptr_t sneaking = 0;
    uintptr_t dimension = 0, position = 0, fishingTable = 0;
    uintptr_t gameMode = 0, destroyProgress = 0, pickRange = 0;
    uintptr_t usingItem = 0, remainingUse = 0, itemIdentifier = 0, maximumUse = 0;
    struct {
        uintptr_t stack = 0, top = 0, release = 0;
        uintptr_t sceneTable = 0, controllerTable = 0, modelTable = 0, boolTable = 0, netease = 0;
    } hud;
    std::atomic<bool> targetsInstalled{false};
};

}
