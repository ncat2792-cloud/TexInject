#pragma once

#include "InventoryTransactions.h"
#include <array>
#include <string>
#include <string_view>

namespace infinite {

struct ToolCandidate {
    std::string identifier;
    float progress = 0;
    int32_t remainingDurability = 0;
    int32_t stackId = 0;
    uint16_t count = 0;
};

struct ToolInventory {
    uint8_t selected;
    std::array<ToolCandidate, InventoryTransactions::Position::playerSlots> slots{};
};

bool shovelBlock(std::string_view identifier);
std::optional<uint16_t> bestTool(std::string_view block, const ToolInventory& inventory, bool backpack);
std::optional<uint16_t> toolDestination(const ToolInventory& inventory, uint8_t original);

}
