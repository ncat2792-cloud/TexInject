#pragma once

#include "InventoryTransactions.h"
#include <array>
#include <string>
#include <string_view>

namespace infinite::farming {

enum class Crop { None, Wheat, Carrot, Potato, Beetroot };
struct Position {
    int32_t x, y, z;
    bool operator==(const Position&) const = default;
};
struct Item {
    std::string identifier;
    int32_t networkId = 0, fortune = 0, silkTouch = 0, remaining = 0;
    uint16_t count = 0;
};
struct Inventory {
    uint8_t selected;
    std::array<Item, InventoryTransactions::Position::playerSlots> slots{};
};
Crop crop(std::string_view identifier);
std::string_view identifier(Crop crop);
std::string_view seed(Crop crop);
bool mature(Crop crop, uint16_t aux);
std::optional<uint16_t> fortuneTool(const Inventory& inventory);
std::optional<uint16_t> seedSlot(const Inventory& inventory, Crop crop);
uint16_t workingSlot(const Inventory& inventory, uint8_t original);
bool sameItem(const Item& first, const Item& second, bool compareCount);
bool harvestable(const Item& item);

class Scan {
public:
    static constexpr size_t positionCount = 145;
    static const std::array<Position, positionCount> offsets;
    Position next(Position anchor);
    void remember(Position position);
    void forget(Position position);
    std::optional<Position> watched(Position anchor);
    void reset();

private:
    std::optional<Position> anchor;
    size_t cursor = 0, watchCursor = 0, replace = 0;
    std::array<std::optional<Position>, 32> growing{};
};

}
