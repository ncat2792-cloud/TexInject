#include "ConstructionPlan.h"
#include "CommandFormatter.h"
#include <algorithm>
#include <array>
#include <climits>
#include <iterator>
#include <unordered_map>

namespace infinite::building {
namespace {

constexpr int32_t horizontalLimit = 30000000;
constexpr int32_t verticalLimit = 4096;
constexpr int32_t regionSpan = 48;
constexpr int64_t maxFillVolume = 32768;
constexpr size_t phaseCount = static_cast<size_t>(BlockMapper::Phase::DependentAttachment) + 1;

int32_t floorDiv(int32_t value, int32_t divisor) {
    const int32_t q = value / divisor;
    const int32_t r = value % divisor;
    return (r != 0 && value < 0) ? q - 1 : q;
}

struct CoordKey {
    int32_t x;
    int32_t y;
    int32_t z;
    bool operator==(const CoordKey&) const = default;
};

struct CoordHash {
    size_t operator()(const CoordKey& key) const noexcept {
        uint64_t h = static_cast<uint64_t>(static_cast<uint32_t>(key.x)) * 0x9e3779b185ebca87ULL;
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(key.y)) * 0xc2b2ae3d27d4eb4fULL;
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(key.z)) * 0x165667b19e3779f9ULL;
        h ^= h >> 33;
        return static_cast<size_t>(h);
    }
};

using CellIndex = std::unordered_map<CoordKey, size_t, CoordHash>;

std::string setblock(const Document::Position& position, std::string_view argument) {
    return "/setblock " + std::to_string(position[0]) + ' ' + std::to_string(position[1]) + ' ' +
        std::to_string(position[2]) + ' ' + std::string(argument);
}

std::string fillCommand(const Document::Position& low, const Document::Position& high, std::string_view argument) {
    if (low == high) return setblock(low, argument);
    return "/fill " + std::to_string(low[0]) + ' ' + std::to_string(low[1]) + ' ' + std::to_string(low[2]) + ' ' +
        std::to_string(high[0]) + ' ' + std::to_string(high[1]) + ' ' + std::to_string(high[2]) + ' ' +
        std::string(argument);
}

bool cellMatches(const CellIndex& index, std::span<const Placement> slice, const std::vector<uint8_t>& consumed,
    int32_t x, int32_t y, int32_t z, std::string_view argument) {
    const auto found = index.find(CoordKey{x, y, z});
    if (found == index.end()) return false;
    const size_t slot = found->second;
    return !consumed[slot] && slice[slot].argument == argument;
}

bool rowMatches(const CellIndex& index, std::span<const Placement> slice, const std::vector<uint8_t>& consumed,
    int32_t x0, int32_t x1, int32_t y, int32_t z, std::string_view argument) {
    for (int32_t x = x0; x <= x1; ++x) {
        if (!cellMatches(index, slice, consumed, x, y, z, argument)) return false;
    }
    return true;
}

bool layerMatches(const CellIndex& index, std::span<const Placement> slice, const std::vector<uint8_t>& consumed,
    int32_t x0, int32_t x1, int32_t y, int32_t z0, int32_t z1, std::string_view argument) {
    for (int32_t z = z0; z <= z1; ++z) {
        if (!rowMatches(index, slice, consumed, x0, x1, y, z, argument)) return false;
    }
    return true;
}

void markConsumed(const CellIndex& index, std::vector<uint8_t>& consumed,
    const Document::Position& low, const Document::Position& high) {
    for (int32_t y = low[1]; y <= high[1]; ++y) {
        for (int32_t z = low[2]; z <= high[2]; ++z) {
            for (int32_t x = low[0]; x <= high[0]; ++x) {
                consumed[index.at(CoordKey{x, y, z})] = 1;
            }
        }
    }
}

void compressPhaseSlice(std::span<const Placement> slice, std::vector<std::string>& out) {
    if (slice.size() == 1) {
        out.push_back(setblock(slice[0].position, slice[0].argument));
        return;
    }
    CellIndex index;
    index.reserve(slice.size());
    for (size_t i = 0; i < slice.size(); ++i) {
        const Document::Position& p = slice[i].position;
        index[CoordKey{p[0], p[1], p[2]}] = i;
    }
    std::vector<uint8_t> consumed(slice.size(), 0);
    for (size_t i = 0; i < slice.size(); ++i) {
        if (consumed[i]) continue;
        const Document::Position& origin = slice[i].position;
        const std::string_view arg = slice[i].argument;
        int32_t x0 = origin[0], x1 = origin[0];
        int32_t y0 = origin[1], y1 = origin[1];
        int32_t z0 = origin[2], z1 = origin[2];

        while (int64_t{x1 - x0 + 2} <= maxFillVolume && cellMatches(index, slice, consumed, x1 + 1, y0, z0, arg)) ++x1;
        while (int64_t{x1 - x0 + 2} <= maxFillVolume && cellMatches(index, slice, consumed, x0 - 1, y0, z0, arg)) --x0;
        const int64_t width = int64_t{x1 - x0 + 1};

        while (width * int64_t{z1 - z0 + 2} <= maxFillVolume && rowMatches(index, slice, consumed, x0, x1, y0, z1 + 1, arg)) ++z1;
        while (width * int64_t{z1 - z0 + 2} <= maxFillVolume && rowMatches(index, slice, consumed, x0, x1, y0, z0 - 1, arg)) --z0;
        const int64_t area = width * int64_t{z1 - z0 + 1};

        while (area * int64_t{y1 - y0 + 2} <= maxFillVolume && layerMatches(index, slice, consumed, x0, x1, y1 + 1, z0, z1, arg)) ++y1;
        while (area * int64_t{y1 - y0 + 2} <= maxFillVolume && layerMatches(index, slice, consumed, x0, x1, y0 - 1, z0, z1, arg)) --y0;

        const Document::Position low{x0, y0, z0};
        const Document::Position high{x1, y1, z1};
        markConsumed(index, consumed, low, high);
        out.push_back(fillCommand(low, high, arg));
    }
}

}

std::vector<Placement> placementPlan(const Document& document, const BlockMapper& mapper,
    Document::Position origin) {
    std::array<std::vector<Placement>, phaseCount> phases;
    document.visit([&](const Document::Block& block) {
        BlockMapper::Spec target;
        try {
            target = mapper.map(block);
        } catch (const Error& failure) {
            if (failure.code != "building_mapping") throw;
            return;
        }
        if (target.phase == BlockMapper::Phase::Clear) return;
        Document::Position position;
        for (size_t axis = 0; axis < position.size(); ++axis) {
            const int64_t value = int64_t{origin[axis]} + block.position[axis];
            const int32_t limit = axis == 1 ? verticalLimit : horizontalLimit;
            if (value < -limit || value > limit) throw Error("building_coordinate", "建筑边界超出游戏范围");
            position[axis] = static_cast<int32_t>(value);
        }
        phases[static_cast<size_t>(target.phase)].push_back(
            {position, placementBlockArgument(target.identifier, target.aux), target.phase});
    });
    size_t count = 0;
    for (const std::vector<Placement>& phase : phases) count += phase.size();
    if (count == 0) throw Error("building_empty", "建筑没有可放置的目标方块");
    std::vector<Placement> result;
    result.reserve(count);
    for (std::vector<Placement>& phase : phases)
        result.insert(result.end(), std::make_move_iterator(phase.begin()), std::make_move_iterator(phase.end()));
    return result;
}

std::vector<std::string> compilePlacementCommands(std::span<const Placement> placements) {
    std::vector<std::string> commands;
    size_t cursor = 0;
    while (cursor < placements.size()) {
        const BlockMapper::Phase phase = placements[cursor].phase;
        size_t end = cursor + 1;
        while (end < placements.size() && placements[end].phase == phase) ++end;
        compressPhaseSlice(placements.subspan(cursor, end - cursor), commands);
        cursor = end;
    }
    return commands;
}

std::vector<std::string> compileRegionCommands(std::span<const Placement> placements) {
    if (placements.empty()) return {};
    struct RegionKey {
        int32_t rx = 0;
        int32_t rz = 0;
        bool operator==(const RegionKey&) const = default;
    };
    struct RegionHash {
        size_t operator()(const RegionKey& k) const noexcept {
            return static_cast<size_t>(static_cast<uint64_t>(static_cast<uint32_t>(k.rx)) * 0x9e3779b185ebca87ULL ^
                static_cast<uint64_t>(static_cast<uint32_t>(k.rz)) * 0xc2b2ae3d27d4eb4fULL);
        }
    };
    struct RegionBucket {
        RegionKey key;
        int32_t minX = INT32_MAX, maxX = INT32_MIN;
        int32_t minY = INT32_MAX, maxY = INT32_MIN;
        int32_t minZ = INT32_MAX, maxZ = INT32_MIN;
        std::array<std::vector<Placement>, phaseCount> phases;
    };
    std::unordered_map<RegionKey, size_t, RegionHash> regionIndex;
    std::vector<RegionBucket> regions;
    for (const Placement& p : placements) {
        const RegionKey key{floorDiv(p.position[0], regionSpan), floorDiv(p.position[2], regionSpan)};
        auto [it, inserted] = regionIndex.emplace(key, regions.size());
        if (inserted) {
            regions.emplace_back();
            regions.back().key = key;
        }
        RegionBucket& bucket = regions[it->second];
        if (p.position[0] < bucket.minX) bucket.minX = p.position[0];
        if (p.position[0] > bucket.maxX) bucket.maxX = p.position[0];
        if (p.position[1] < bucket.minY) bucket.minY = p.position[1];
        if (p.position[1] > bucket.maxY) bucket.maxY = p.position[1];
        if (p.position[2] < bucket.minZ) bucket.minZ = p.position[2];
        if (p.position[2] > bucket.maxZ) bucket.maxZ = p.position[2];
        bucket.phases[static_cast<size_t>(p.phase)].push_back(p);
    }
    std::vector<size_t> order(regions.size());
    for (size_t i = 0; i < regions.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        const RegionKey& ka = regions[a].key;
        const RegionKey& kb = regions[b].key;
        if (ka.rz != kb.rz) return ka.rz < kb.rz;
        return (ka.rz & 1) == 0 ? (ka.rx < kb.rx) : (ka.rx > kb.rx);
    });

    constexpr int32_t minimumProbeY = -60;
    constexpr int32_t maximumProbeY = 315;
    std::vector<std::string> commands;
    for (size_t idx : order) {
        const RegionBucket& region = regions[idx];
        const int32_t probeY = std::clamp(region.minY, minimumProbeY, maximumProbeY);
        const std::string begin = std::to_string(region.minX) + " " + std::to_string(probeY) + " " +
            std::to_string(region.minZ);
        const std::string end = std::to_string(region.maxX) + " " + std::to_string(probeY) + " " +
            std::to_string(region.maxZ);
        commands.push_back("/tickingarea remove infinitecz_build");
        commands.push_back("/tickingarea add " + begin + " " + end + " infinitecz_build true");
        for (const std::vector<Placement>& slice : region.phases) {
            if (!slice.empty()) compressPhaseSlice(slice, commands);
        }
    }
    commands.push_back("/tickingarea remove infinitecz_build");
    return commands;
}

std::vector<std::string> placementCommands(const Document& document, const BlockMapper& mapper,
    Document::Position origin) {
    const std::vector<Placement> placements = placementPlan(document, mapper, origin);
    return compilePlacementCommands(placements);
}

std::vector<std::string> undoCommands(std::span<const Placement> placements,
    std::span<const std::string> originalArguments) {
    if (placements.empty() || placements.size() != originalArguments.size())
        throw Error("building_undo", "撤销计划与采集结果长度不一致");
    std::vector<Placement> reversed;
    reversed.reserve(placements.size());
    for (size_t index = placements.size(); index-- > 0;) {
        reversed.push_back({placements[index].position, originalArguments[index], placements[index].phase});
    }
    return compilePlacementCommands(reversed);
}

}
