#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace infinite::formats {

struct LitematicLimits {
    size_t voxels = 64U * 1024U * 1024U;
    size_t nbtBytes = 256U * 1024U * 1024U;
};

struct Litematic {
    using Tags = std::vector<std::vector<uint8_t>>;
    struct BlockState {
        std::string name;
        std::vector<std::pair<std::string, std::string>> properties;
        bool operator==(const BlockState&) const = default;
    };
    struct Region {
        std::string name;
        std::array<int32_t, 3> position, signedSize;
        std::vector<BlockState> palette;
        // X varies fastest, then Z and Y. Indexing starts at the minimum corner.
        std::vector<uint16_t> voxels;
        Tags tags;
        bool operator==(const Region&) const = default;
    };
    std::string rootName;
    Tags tags;
    std::vector<Region> regions;
    bool operator==(const Litematic&) const = default;
};

Litematic readLitematic(std::span<const uint8_t> source, LitematicLimits limits = {});
std::vector<uint8_t> writeLitematic(const Litematic& document, LitematicLimits limits = {});

}
