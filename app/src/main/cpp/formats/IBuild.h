#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace infinite::formats {

struct IBuild {
    struct RawBlock {
        std::array<int32_t, 3> position;
        uint16_t aux;
        int32_t legacyId;
        std::string identifier, stateJson, entityJson;
        bool operator==(const RawBlock&) const = default;
    };
    struct CommandBlock {
        std::array<int32_t, 3> position;
        uint16_t mode;
        uint8_t flags;
        int32_t tickDelay;
        std::string command, lastOutput, name, filteredName;
        bool operator==(const CommandBlock&) const = default;
    };
    std::array<int32_t, 3> dimensions;
    std::array<int32_t, 3> sourceOrigin;
    std::string name;
    std::vector<std::string> palette;
    std::vector<RawBlock> rawBlocks;
    std::vector<CommandBlock> commandBlocks;
    // X varies fastest, then Z, then Y. Palette 0 means air unless there is a raw block at that cell.
    std::vector<uint16_t> indices;
    bool operator==(const IBuild&) const = default;
};

IBuild readIBuild(std::span<const uint8_t> source);
std::vector<uint8_t> writeIBuild(const IBuild& building);

}
