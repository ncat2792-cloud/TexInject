#include "Farming.h"
#include <algorithm>
#include <cassert>

namespace infinite::farming {

Crop crop(std::string_view name) {
    if (name == "minecraft:wheat") return Crop::Wheat;
    if (name == "minecraft:carrots") return Crop::Carrot;
    if (name == "minecraft:potatoes") return Crop::Potato;
    if (name == "minecraft:beetroot") return Crop::Beetroot;
    return Crop::None;
}

std::string_view identifier(Crop value) {
    switch (value) {
    case Crop::Wheat: return "minecraft:wheat";
    case Crop::Carrot: return "minecraft:carrots";
    case Crop::Potato: return "minecraft:potatoes";
    case Crop::Beetroot: return "minecraft:beetroot";
    case Crop::None: break;
    }
    assert(false);
    std::abort();
}

std::string_view seed(Crop value) {
    switch (value) {
    case Crop::Wheat: return "minecraft:wheat_seeds";
    case Crop::Carrot: return "minecraft:carrot";
    case Crop::Potato: return "minecraft:potato";
    case Crop::Beetroot: return "minecraft:beetroot_seeds";
    case Crop::None: break;
    }
    assert(false);
    std::abort();
}

bool mature(Crop value, uint16_t aux) { return value != Crop::None && aux == 7; }

namespace {
bool tool(std::string_view name) {
    if (!name.starts_with("minecraft:")) return false;
    if (name == "minecraft:shears") return true;
    for (std::string_view suffix : {"_pickaxe", "_axe", "_hoe", "_shovel", "_sword"})
        if (name.ends_with(suffix)) return true;
    return false;
}

size_t appendColumn(std::array<Position, Scan::positionCount>& positions, size_t index, int32_t x, int32_t z) {
    constexpr std::array<int32_t, 5> heights{-1, -2, 0, -3, 1};
    for (int32_t y : heights) positions[index++] = {x, y, z};
    return index;
}
}

std::optional<uint16_t> fortuneTool(const Inventory& inventory) {
    constexpr uint16_t hotbarSlots = InventoryTransactions::Position::hotbarSlots;
    std::optional<uint16_t> best;
    for (uint16_t index = 0; index < inventory.slots.size(); ++index) {
        const Item& item = inventory.slots[index];
        if (!item.count || !tool(item.identifier) || item.fortune <= 0 || item.silkTouch || item.remaining <= 1) continue;
        if (!best) {
            best = index;
            continue;
        }
        const Item& previous = inventory.slots[*best];
        if (item.fortune > previous.fortune || (item.fortune == previous.fortune && index == inventory.selected) ||
            (item.fortune == previous.fortune && *best != inventory.selected && index < hotbarSlots && *best >= hotbarSlots)) best = index;
    }
    return best;
}

std::optional<uint16_t> seedSlot(const Inventory& inventory, Crop value) {
    const std::string_view wanted = seed(value);
    const Item& selected = inventory.slots[inventory.selected];
    if (selected.count && selected.identifier == wanted) return inventory.selected;
    for (uint16_t index = 0; index < inventory.slots.size(); ++index) {
        const Item& item = inventory.slots[index];
        if (item.count && item.identifier == wanted) return index;
    }
    return {};
}

uint16_t workingSlot(const Inventory& inventory, uint8_t original) {
    constexpr uint16_t hotbarSlots = InventoryTransactions::Position::hotbarSlots;
    for (uint16_t index = 0; index < hotbarSlots; ++index)
        if (index != original && inventory.slots[index].identifier.empty()) return index;
    for (uint16_t reverse = hotbarSlots; reverse > 0; --reverse) {
        const uint16_t index = reverse - 1;
        if (index != original && index != inventory.selected) return index;
    }
    std::abort();
}

bool sameItem(const Item& first, const Item& second, bool compareCount) {
    return first.identifier == second.identifier && (first.identifier.empty() ||
        (first.networkId == second.networkId && first.fortune == second.fortune && first.silkTouch == second.silkTouch &&
            (!compareCount || first.count == second.count)));
}

bool harvestable(const Item& item) {
    return item.identifier.empty() || (item.count > 0 && (!tool(item.identifier) || item.remaining > 1));
}

const std::array<Position, Scan::positionCount> Scan::offsets = [] {
    std::array<Position, positionCount> positions{};
    size_t index = 0;
    for (int32_t ring = 0; ring <= 3; ++ring) {
        for (int32_t x = -ring; x <= ring; ++x) {
            for (int32_t z = -ring; z <= ring; ++z) {
                if (std::max(std::abs(x), std::abs(z)) != ring || x * x + z * z > 9) continue;
                index = appendColumn(positions, index, x, z);
            }
        }
    }
    assert(index == positionCount);
    return positions;
}();

Position Scan::next(Position origin) {
    if (anchor != origin) {
        anchor = origin;
        cursor = 0;
    }
    const Position offset = offsets[cursor];
    cursor = (cursor + 1) % offsets.size();
    return {origin.x + offset.x, origin.y + offset.y, origin.z + offset.z};
}

void Scan::remember(Position position) {
    for (const std::optional<Position>& item : growing) if (item == position) return;
    for (std::optional<Position>& item : growing) {
        if (item) continue;
        item = position;
        return;
    }
    growing[replace] = position;
    replace = (replace + 1) % growing.size();
}

void Scan::forget(Position position) {
    for (std::optional<Position>& item : growing) if (item == position) item.reset();
}

std::optional<Position> Scan::watched(Position origin) {
    for (size_t index = 0; index < growing.size(); ++index) {
        std::optional<Position>& item = growing[watchCursor];
        watchCursor = (watchCursor + 1) % growing.size();
        if (!item) continue;
        const int64_t x = int64_t(item->x) - origin.x, z = int64_t(item->z) - origin.z;
        const int64_t y = int64_t(item->y) - origin.y;
        if (x * x + z * z <= 9 && y >= -3 && y <= 1) return item;
        item.reset();
    }
    return {};
}

void Scan::reset() {
    anchor.reset();
    growing = {};
    cursor = 0;
    watchCursor = 0;
    replace = 0;
}

}
