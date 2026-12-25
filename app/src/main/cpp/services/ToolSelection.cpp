#include "ToolSelection.h"

namespace infinite {

bool shovelBlock(std::string_view identifier) {
    const size_t separator = identifier.find(':');
    if (separator != identifier.npos) identifier.remove_prefix(separator + 1);
    constexpr std::array names{"dirt", "coarse_dirt", "rooted_dirt", "grass", "grass_block", "sand", "red_sand",
        "gravel", "clay", "snow", "snow_layer", "grass_path", "dirt_path", "farmland", "soul_sand", "soul_soil",
        "mud", "muddy_mangrove_roots", "podzol", "mycelium"};
    for (std::string_view name : names) {
        if (identifier == name) return true;
    }
    constexpr std::string_view powder = "_concrete_powder";
    return identifier.size() > powder.size() && identifier.ends_with(powder);
}

std::optional<uint16_t> bestTool(std::string_view block, const ToolInventory& inventory, bool backpack) {
    constexpr int32_t minimumDurability = 5;
    const bool shovel = shovelBlock(block);
    uint16_t limit = InventoryTransactions::Position::hotbarSlots;
    if (backpack) limit = InventoryTransactions::Position::playerSlots;
    std::optional<uint16_t> best;
    for (uint16_t slot = 0; slot < limit; ++slot) {
        const ToolCandidate& item = inventory.slots[slot];
        if (item.identifier.empty() || item.progress <= 0 ||
            (item.remainingDurability > 0 && item.remainingDurability < minimumDurability)) continue;
        if (shovel && !item.identifier.ends_with("_shovel")) continue;
        if (slot >= InventoryTransactions::Position::hotbarSlots && (item.stackId <= 0 || item.count == 0)) continue;
        if (!best || item.progress > inventory.slots[*best].progress) best = slot;
    }
    return best;
}

std::optional<uint16_t> toolDestination(const ToolInventory& inventory, uint8_t original) {
    std::optional<uint16_t> destination;
    for (int32_t slot = InventoryTransactions::Position::hotbarSlots - 1; slot >= 0; --slot) {
        if (slot == inventory.selected || slot == original) continue;
        if (!destination) destination = static_cast<uint16_t>(slot);
        if (inventory.slots[slot].identifier.empty()) return static_cast<uint16_t>(slot);
    }
    return destination;
}

}
