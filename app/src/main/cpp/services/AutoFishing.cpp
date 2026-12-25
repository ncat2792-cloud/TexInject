#include "AutoFishing.h"

#include <cassert>

namespace infinite {
namespace {
constexpr std::chrono::milliseconds castCooldown{1500};
constexpr std::chrono::milliseconds spawnWindow{2000};
constexpr size_t resultLimit = 128;

std::map<FishingStatistics::Item, uint64_t> counts(const FishingStatistics::Inventory& inventory) {
    std::map<FishingStatistics::Item, uint64_t> totals;
    for (const FishingStatistics::Stack& stack : inventory) {
        if (stack.count) totals[stack.item] += stack.count;
    }
    return totals;
}
}

void FishingCycle::reset(Time now, std::chrono::milliseconds delay) {
    *this = {};
    next = now + delay;
}

FishingCycle::Action FishingCycle::observe(Time now, int64_t uid, bool bite) {
    if (uid == noHook) {
        if (phase == Phase::Fishing) {
            phase = Phase::Cooldown;
            hook = noHook;
            next = now + castCooldown;
        }
        if (phase == Phase::WaitingHook && now < spawnDeadline) return Action::None;
        if (now < next) return Action::None;
        phase = Phase::Idle;
        hook = noHook;
        return Action::Cast;
    }
    if (phase == Phase::Reeling && uid == hook) return Action::None;
    hook = uid;
    phase = Phase::Fishing;
    if (bite && now >= next) return Action::Reel;
    return Action::None;
}

void FishingCycle::commit(Action action, Time now, int64_t uid) {
    assert(action != Action::None);
    if (action == Action::Cast) {
        assert(uid == noHook);
        phase = Phase::WaitingHook;
        hook = noHook;
        spawnDeadline = now + spawnWindow;
        next = now;
        return;
    }
    assert(uid != noHook);
    phase = Phase::Reeling;
    hook = uid;
    next = now + castCooldown;
}

void FishingStatistics::start(uint64_t revision, const std::optional<Inventory>& baseline) {
    ++session;
    reels = 0;
    notifiedReels = 0;
    notifiedSummary = false;
    gained.clear();
    truncated = false;
    reason = StopReason::None;
    world = revision;
    previous = baseline;
    inventoryReady = previous.has_value();
}

void FishingStatistics::stop(StopReason stopped) {
    assert(stopped != StopReason::None);
    reason = stopped;
    world = 0;
}

void FishingStatistics::replace(uint64_t revision, const Inventory& inventory) {
    if (revision == world) updateCounts(inventory);
}

void FishingStatistics::update(uint64_t revision, size_t index, Stack stack) {
    assert(index < slots);
    if (revision != world || !previous) return;
    Inventory inventory = *previous;
    inventory[index] = stack;
    updateCounts(inventory);
}

void FishingStatistics::observationLost(uint64_t revision) {
    if (revision != world) return;
    if (inventoryReady) truncated = true;
    previous.reset();
}

void FishingStatistics::reeled() {
    assert(world != 0);
    ++reels;
}

FishingStatistics::Notice FishingStatistics::takeNotice() {
    if (notifiedSummary) return Notice::None;
    if (reason != StopReason::None) {
        notifiedSummary = true;
        return Notice::Summary;
    }
    if (reels == notifiedReels) return Notice::None;
    notifiedReels = reels;
    return Notice::Reel;
}

void FishingStatistics::updateCounts(const Inventory& inventory) {
    if (previous) {
        std::map<Item, uint64_t> before = counts(*previous);
        for (const std::pair<const Item, uint64_t>& stack : counts(inventory)) {
            const uint64_t old = before[stack.first];
            if (stack.second <= old) continue;
            const std::map<Item, uint64_t>::iterator item = gained.find(stack.first);
            if (item != gained.end()) {
                item->second += stack.second - old;
                continue;
            }
            if (gained.size() == resultLimit) {
                truncated = true;
                continue;
            }
            gained.emplace(stack.first, stack.second - old);
        }
    }
    previous = inventory;
    inventoryReady = true;
}

}
