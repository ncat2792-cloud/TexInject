#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace infinite::formats {

struct SchematicLimits {
    size_t voxels = 64U * 1024U * 1024U;
    size_t nbtBytes = 256U * 1024U * 1024U;
};

struct LegacyVoxel {
    uint16_t id;
    uint8_t data;
    bool operator==(const LegacyVoxel&) const = default;
};

struct MCEdit {
    std::string materials = "Alpha";
    std::vector<LegacyVoxel> voxels;
    bool operator==(const MCEdit&) const = default;
};

using SchematicTags = std::vector<std::vector<uint8_t>>;

struct SpongeV2 {
    enum class Layout { V2, V3, V3Envelope, IndexedBlocks };
    static constexpr int32_t exportDataVersion = 3953;
    std::optional<int32_t> dataVersion = exportDataVersion;
    // The vector index is the file's palette ID. Empty entries are unused IDs.
    std::vector<std::string> palette;
    std::vector<uint16_t> voxels;
    Layout layout = Layout::V2;
    SchematicTags blockTags;
    std::vector<uint8_t> indexedBlockData;
    std::optional<int32_t> layoutVersion = 2;
    std::optional<std::array<int32_t, 3>> indexedSpongeOffset;
    std::optional<std::string> indexedMaterials;
    std::array<std::optional<int32_t>, 3> worldEditOffsets{};
    bool operator==(const SpongeV2&) const = default;
};

struct Schematic {
    std::array<int32_t, 3> dimensions{};
    std::array<int32_t, 3> offset{};
    std::variant<MCEdit, SpongeV2> blocks;
    // Complete named NBT tags retain metadata, entity lists and vendor payloads
    // independently of block decoding. They carry file data only.
    SchematicTags extraTags;
    // The unnamed v3 NBT root can have extensions alongside its Schematic compound.
    SchematicTags envelopeTags;
    bool operator==(const Schematic&) const = default;
};

// Voxels are ordered X, then Z, then Y. Input may be gzip or raw big-endian NBT.
Schematic readSchematic(std::span<const uint8_t> source, SchematicLimits limits = {});
std::vector<uint8_t> writeSchematic(const Schematic& schematic, SchematicLimits limits = {});

}
