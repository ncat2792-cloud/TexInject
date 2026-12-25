#include "HotbarRefill.h"
#include <cassert>

namespace infinite {
namespace {
constexpr std::chrono::milliseconds stableEmpty{35};
constexpr std::chrono::seconds eventWindow{2};
using Transactions = InventoryTransactions;
}

bool HotbarRefill::identified(const Item& item) {
    return item.count > 0 && item.networkId > 0 && !item.identity.empty();
}

bool HotbarRefill::sameItem(const Item& first, const Item& second) {
    return first.runtimeId == second.runtimeId && first.aux == second.aux && first.identity == second.identity;
}

std::optional<uint32_t> HotbarRefill::total(const Snapshot& snapshot, const Item& reference) {
    if (!identified(reference)) return std::nullopt;
    uint32_t count = 0;
    for (const Item& item : snapshot.slots) {
        if (item.count == 0 || item.runtimeId != reference.runtimeId || item.aux != reference.aux) continue;
        if (!identified(item)) return std::nullopt;
        if (sameItem(item, reference)) count += item.count;
    }
    return count;
}

std::optional<Transactions::Transfer> HotbarRefill::source(const Snapshot& snapshot, const Item& reference,
    const std::set<int32_t>& fenced) {
    std::optional<uint16_t> best;
    for (uint16_t slot = Transactions::Position::hotbarSlots; slot < snapshot.slots.size(); ++slot) {
        const Item& item = snapshot.slots[slot];
        if (!identified(item) || !sameItem(item, reference) || fenced.contains(item.networkId)) continue;
        if (!best || item.count > snapshot.slots[*best].count) best = slot;
    }
    if (!best) return std::nullopt;
    const Item& item = snapshot.slots[*best];
    return Transactions::Transfer{Transactions::Transfer::Kind::Refill,
        {{Transactions::Position::playerInventory, *best}, item.networkId, item.count},
        {{Transactions::Position::playerInventory, snapshot.selected}, 0, 0}, item.count};
}

std::optional<Transactions::Transfer> HotbarRefill::observe(const Snapshot& snapshot, Time now,
    const std::set<int32_t>& fenced) {
    assert(snapshot.selected < Transactions::Position::hotbarSlots);
    if (previous && (previous->selected != snapshot.selected || now - previous->at > eventWindow)) reset();
    const Item& selected = snapshot.slots[snapshot.selected];
    std::optional<Transactions::Transfer> next;
    if (selected.count > 0) depleted.reset();
    if (previous && selected.count == 0 && !depleted && identified(previous->item))
        depleted = Depletion{previous->item, previous->total, now};
    if (depleted) {
        const Item& exhausted = depleted->item;
        bool moved = false;
        for (const Item& item : snapshot.slots) {
            if (item.networkId == exhausted.networkId) moved = true;
        }
        const std::optional<uint32_t> currentTotal = total(snapshot, exhausted);
        const bool merged = depleted->total && currentTotal &&
            *currentTotal > *depleted->total - exhausted.count;
        if (moved || merged || now - depleted->at > eventWindow) depleted.reset();
        else if (now - depleted->at >= stableEmpty) {
            next = source(snapshot, exhausted, fenced);
            depleted.reset();
        }
    }
    previous = Observation{snapshot.selected, selected, total(snapshot, selected), now};
    return next;
}

std::optional<std::string_view> HotbarRefill::watchedItemId() const {
    if (depleted && !depleted->item.itemId.empty()) return depleted->item.itemId;
    if (previous && previous->item.count > 0 && !previous->item.itemId.empty()) return previous->item.itemId;
    return std::nullopt;
}

void HotbarRefill::reset() {
    previous.reset();
    depleted.reset();
}

}
