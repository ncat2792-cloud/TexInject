#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace infinite::formats {

struct Bdx {
    using Position = std::array<int32_t, 3>;
    struct Command {
        uint16_t mode = 0;
        int32_t tickDelay = 0;
        std::string text, name, lastOutput;
        bool executeFirst = false, trackOutput = true, conditional = false, needRedstone = true;
        bool operator==(const Command&) const = default;
    };
    struct Item {
        std::string identifier;
        uint8_t count, slot;
        uint16_t aux;
        bool operator==(const Item&) const = default;
    };
    struct Block {
        Position position{};
        std::string identifier, states;
        uint16_t aux = 0;
        std::optional<Command> command;
        std::vector<Item> items;
        std::vector<uint8_t> entityNbt;
        bool operator==(const Block&) const = default;
    };
    struct RuntimeBlock { std::string identifier; uint16_t aux; };
    using RuntimeLookup = std::function<RuntimeBlock(uint8_t, uint32_t)>;
    std::string author;
    // Sorted coordinates retain the last placement at each stream position.
    std::vector<Block> blocks;
    bool operator==(const Bdx&) const = default;
};

Bdx readBdx(std::span<const uint8_t> source, const Bdx::RuntimeLookup& runtime = {});
std::vector<uint8_t> writeBdx(const Bdx& document);

}
