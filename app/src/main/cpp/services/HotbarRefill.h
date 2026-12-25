#pragma once

#include "InventoryTransactions.h"
#include <array>
#include <string>

namespace infinite {

class HotbarRefill {
public:
    struct Item {
        int32_t runtimeId = 0;
        uint16_t aux = 0;
        int32_t networkId = 0;
        uint16_t count = 0;
        std::string itemId;
        std::string identity;
    };
    struct Snapshot {
        uint8_t selected;
        std::array<Item, InventoryTransactions::Position::playerSlots> slots{};
    };
    using Time = InventoryTransactions::Time;
    std::optional<InventoryTransactions::Transfer> observe(const Snapshot& snapshot, Time now,
        const std::set<int32_t>& fenced);
    std::optional<std::string_view> watchedItemId() const;
    void reset();

private:
    struct Observation {
        uint8_t selected;
        Item item;
        std::optional<uint32_t> total;
        Time at;
    };
    struct Depletion {
        Item item;
        std::optional<uint32_t> total;
        Time at;
    };
    static bool identified(const Item& item);
    static bool sameItem(const Item& first, const Item& second);
    static std::optional<uint32_t> total(const Snapshot& snapshot, const Item& item);
    static std::optional<InventoryTransactions::Transfer> source(const Snapshot& snapshot, const Item& item,
        const std::set<int32_t>& fenced);
    std::optional<Observation> previous;
    std::optional<Depletion> depleted;
};

}
