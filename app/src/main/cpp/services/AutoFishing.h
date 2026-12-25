#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <compare>
#include <map>
#include <optional>
#include <string>

namespace infinite {

class FishingCycle {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    enum class Action { None, Cast, Reel };
    static constexpr int64_t noHook = -1;

    void reset(Time now, std::chrono::milliseconds delay);
    Action observe(Time now, int64_t uid, bool bite);
    void commit(Action action, Time now, int64_t uid);

private:
    enum class Phase { Idle, WaitingHook, Fishing, Reeling, Cooldown };
    Phase phase = Phase::Idle;
    int64_t hook = noHook;
    Time next{}, spawnDeadline{};
};

class FishingStatistics {
public:
    static constexpr size_t slots = 36;
    enum class StopReason { None, Manual, WorldChanged, RodLost };
    enum class Notice { None, Reel, Summary };
    struct Item {
        int32_t runtimeId;
        uint16_t aux;
        auto operator<=>(const Item&) const = default;
    };
    struct Stack {
        Item item;
        uint32_t count;
    };
    using Inventory = std::array<Stack, slots>;

    void start(uint64_t revision, const std::optional<Inventory>& baseline);
    void stop(StopReason reason);
    void replace(uint64_t revision, const Inventory& inventory);
    void update(uint64_t revision, size_t index, Stack stack);
    void observationLost(uint64_t revision);
    void reeled();
    Notice takeNotice();

    uint64_t session = 0;
    uint64_t reels = 0;
    bool inventoryReady = false;
    bool truncated = false;
    StopReason reason = StopReason::None;
    std::map<Item, uint64_t> gained;

private:
    void updateCounts(const Inventory& next);

    uint64_t world = 0;
    uint64_t notifiedReels = 0;
    bool notifiedSummary = true;
    std::optional<Inventory> previous;
};

}
