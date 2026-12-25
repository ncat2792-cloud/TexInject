#pragma once

#include "FeatureRegistry.h"
#include "services/AutoFishing.h"
#include "services/PlayerActions.h"
#include <atomic>
#include <mutex>
#include <string>
#include <string_view>

namespace infinite::game {

class HookManager;
class InventoryReader;
class Signatures;

class AutoFishingFeature {
public:
    static Feature descriptor();
    static uintptr_t resolve(Signatures& signatures);
    void install(Signatures& signatures, HookManager& hooks);
    bool hookInstalled() const { return installed.load(std::memory_order_acquire); }
    bool accepts(uint32_t packet) const;
    void receive(uint64_t revision, uint32_t packet, std::string_view body);
    void bite(const void* actor, uint32_t event);
    std::function<void(uint32_t)> onBite;

private:
    using Time = FishingCycle::Time;
    using Action = FishingCycle::Action;
    using StopReason = FishingStatistics::StopReason;
    struct Hook {
        uintptr_t actor, registry;
        uint32_t entity;
        bool operator==(const Hook&) const = default;
    };
    struct Bite { Hook hook; Time when; uint64_t generation; };
    struct Pending {
        PlayerActions::Handle ticket;
        Action action;
        int64_t uid;
    };

    static Hook identify(const void* actor);
    static bool ready(const Startup& startup);
    void setEnabled(Startup& startup, std::optional<bool> requested);
    void reset(FeatureReset reason);
    void tick(Startup& startup, void* game);
    void finishAction(Time now);
    void stop(StopReason reason);
    bool takeBite(Hook hook, Time now, uint64_t epoch);
    void sampleInventory(const InventoryReader& reader, void* player);
    Json status(bool ready) const;
    void writeStatistics(cJSON& result) const;
    Json notifications();

    std::atomic<bool> installed{false}, enabled{false};
    std::atomic<uint64_t> generation{0};
    uintptr_t fishingTable = 0;
    mutable std::mutex mutex;
    uint64_t world = 0, serverWorld = 0;
    FishingCycle cycle;
    FishingStatistics statistics;
    std::optional<FishingStatistics::Inventory> serverInventory;
    std::map<int32_t, std::string> itemNames;
    std::optional<Pending> action;
    Time nextSample{};
    Time nextInventorySample{};
    bool currentIdentity = false;
    std::optional<Time> rodLost;
    std::array<Bite, 16> bites{};
    size_t nextBite = 0;
    bool namesChanged = false;
};

}
