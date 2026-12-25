#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace infinite::chest {

struct Stock {
    std::string id, identity;
    int32_t numericId = 0, networkId = 0;
    uint16_t aux = 0, count = 0;
    uint8_t limit = 0;
    bool stackable = false;
    bool operator==(const Stock&) const = default;
};
using Slots = std::vector<Stock>;
struct Address {
    int page;
    uint16_t slot;
    bool operator==(const Address&) const = default;
};
struct Move {
    Address source, destination;
    uint16_t count;
    bool swap;
};
struct Page { int index; Slots slots; };
struct Plan {
    std::vector<Move> moves;
    uint32_t quantity = 0;
    std::string error;
};

bool sameItem(const Stock& first, const Stock& second);
Plan sort(const std::vector<Page>& pages, const Slots& backpack, bool crossChest);
Plan fetch(const std::vector<Page>& pages, const Slots& backpack, const Stock& selected, uint32_t quantity,
    std::optional<Address> source = std::nullopt);

}
