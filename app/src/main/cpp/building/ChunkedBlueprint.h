#pragma once

#include "BlockMapper.h"
#include "Document.h"
#include "ProjectionShapes.h"
#include "core/Json.h"
#include "formats/IBuild.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace infinite::building {

class ChunkedBlueprint {
public:
    static constexpr int32_t subchunkEdge = 16;
    static constexpr size_t subchunkVolume = 4096;

    struct PaletteEntry {
        std::string identifier, states;
        uint16_t aux = 0;
        bool native = false;
        std::string bedrockId;
        uint16_t bedrockAux = 0;
        BlockMapper::Phase phase = BlockMapper::Phase::Structure;
        bool stateful = false;
        bool mapped = false;
        bool skipped = false;
        bool unsupported = false;
        BlockShape shape{};
        CanonicalBlock canonical{};
        std::array<float, 4> fallbackTint{1.0f, 1.0f, 1.0f, 1.0f};
        bool placeable = false;
        uint64_t count = 0;
    };

    struct ChunkMeta {
        std::array<int32_t, 3> coord{};
        uint64_t fileOffset = 0;
        uint32_t byteLength = 0;
        uint16_t blockCount = 0;
        uint8_t encoding = 0;
    };

    struct SubchunkEntry {
        uint16_t localIdx = 0;
        uint32_t paletteId = 0; // 1-based index into palette()
    };

    ~ChunkedBlueprint();
    ChunkedBlueprint(const ChunkedBlueprint&) = delete;
    ChunkedBlueprint& operator=(const ChunkedBlueprint&) = delete;

    static int32_t floorDiv16(int32_t value);
    static uint64_t packSubchunkCoord(int32_t cx, int32_t cy, int32_t cz);
    static std::array<int32_t, 3> localToCoords(uint16_t localIdx);
    static uint16_t coordsToLocal(int32_t lx, int32_t ly, int32_t lz);

    const std::string& format() const { return format_; }
    const std::string& name() const { return name_; }
    const std::filesystem::path& spoolPath() const { return path_; }
    uint64_t count() const { return blockCount_; }
    uint64_t mappedBlocks() const { return mappedBlocks_; }
    uint64_t skippedBlocks() const { return skippedBlocks_; }
    uint64_t unsupportedBlocks() const { return unsupportedBlocks_; }
    Document::Position minimum() const { return lower_; }
    Document::Position maximum() const { return upper_; }
    Document::Position dimensions() const;
    Document::Position sourceOrigin() const { return sourceOrigin_; }
    const std::vector<PaletteEntry>& palette() const { return palette_; }
    const std::vector<ChunkMeta>& chunks() const { return chunks_; }
    const std::unordered_map<int32_t, uint64_t>& layerPlaceableCounts() const { return layerPlaceable_; }
    const std::unordered_map<int32_t, uint64_t>& layerSkippedCounts() const { return layerSkipped_; }
    const std::vector<formats::IBuild::CommandBlock>& commandBlocks() const { return commandBlocks_; }

    std::optional<uint32_t> findChunk(int32_t cx, int32_t cy, int32_t cz) const;
    void readSubchunkDense(uint32_t dirIndex, std::array<uint32_t, subchunkVolume>& outGrid) const;
    void readSubchunkSparse(uint32_t dirIndex, std::vector<SubchunkEntry>& out) const;
    Json materialReport() const;

    static std::shared_ptr<const ChunkedBlueprint> fromDocument(const Document& doc,
        const BlockMapper& mapper, const std::filesystem::path& spoolPath, std::string displayName = {});

private:
    friend class ChunkedBlueprintBuilder;
    ChunkedBlueprint() = default;

    std::filesystem::path path_;
    int fd_ = -1;
    bool ownsFile_ = true;
    std::string format_, name_;
    Document::Position lower_{}, upper_{}, sourceOrigin_{};
    uint64_t blockCount_ = 0, mappedBlocks_ = 0, skippedBlocks_ = 0, unsupportedBlocks_ = 0;
    std::vector<PaletteEntry> palette_;
    std::vector<ChunkMeta> chunks_;
    std::unordered_map<uint64_t, uint32_t> chunkLookup_;
    std::unordered_map<int32_t, uint64_t> layerPlaceable_;
    std::unordered_map<int32_t, uint64_t> layerSkipped_;
    std::vector<formats::IBuild::CommandBlock> commandBlocks_;
};

class ChunkedBlueprintBuilder {
public:
    static constexpr size_t maxActiveSubchunks = 4096;
    static constexpr size_t spillBucketCount = 64;

    ChunkedBlueprintBuilder(std::filesystem::path spoolPath, std::string format, std::string name,
        const BlockMapper& mapper);
    ~ChunkedBlueprintBuilder();
    ChunkedBlueprintBuilder(const ChunkedBlueprintBuilder&) = delete;
    ChunkedBlueprintBuilder& operator=(const ChunkedBlueprintBuilder&) = delete;

    void setSourceOrigin(Document::Position origin) { sourceOrigin_ = origin; }
    void setDisplayName(std::string value) { name_ = std::move(value); }
    void setMonotoneY(bool enabled) { monotoneY_ = enabled; }
    void addCommandBlock(formats::IBuild::CommandBlock cmd) { commandBlocks_.push_back(std::move(cmd)); }

    // Returns 1-based palette ID (0 means air / erase).
    uint32_t internPalette(std::string_view identifier, std::string_view states, uint16_t aux, bool native);
    void setBlock(int32_t x, int32_t y, int32_t z, uint32_t paletteId);
    void flushCompletedYSlice(int32_t completedCy);
    void flushSubchunk(int32_t cx, int32_t cy, int32_t cz);
    std::shared_ptr<const ChunkedBlueprint> finish();

private:
    struct ActiveSubchunk {
        std::array<int32_t, 3> coord{};
        std::array<uint32_t, ChunkedBlueprint::subchunkVolume> grid{};
        std::array<uint64_t, ChunkedBlueprint::subchunkVolume / 64> touched{};
        uint16_t nonAirCount = 0;
    };
    struct PaletteKey {
        std::string identifier, states;
        uint16_t aux = 0;
        bool native = false;
        bool operator==(const PaletteKey&) const = default;
    };
    struct PaletteKeyHash {
        size_t operator()(const PaletteKey& k) const noexcept;
    };

    void writeSubchunkToSpool(const std::array<int32_t, 3>& coord,
        const std::array<uint32_t, ChunkedBlueprint::subchunkVolume>& grid, uint16_t nonAirCount);
    void spillAllActive();
    void mergeSpillBuckets();
    void cleanupTempFiles();

    std::filesystem::path spoolPath_;
    std::string format_, name_;
    const BlockMapper& mapper_;
    Document::Position sourceOrigin_{};
    bool monotoneY_ = false;
    bool usedSpill_ = false;
    bool finished_ = false;

    FILE* spoolFile_ = nullptr;
    uint64_t spoolOffset_ = 0;
    std::vector<uint8_t> spoolIoBuf_;
    std::vector<uint8_t> encodeScratch_;

    std::vector<ChunkedBlueprint::PaletteEntry> palette_;
    std::unordered_map<PaletteKey, uint32_t, PaletteKeyHash> paletteLookup_;
    std::unordered_map<uint64_t, std::unique_ptr<ActiveSubchunk>> active_;
    uint64_t cachedChunkKey_ = UINT64_MAX;
    ActiveSubchunk* cachedChunk_ = nullptr;
    std::array<FILE*, spillBucketCount> spillFiles_{};
    std::array<std::filesystem::path, spillBucketCount> spillPaths_{};
    std::array<bool, spillBucketCount> spillUsed_{};

    std::vector<ChunkedBlueprint::ChunkMeta> chunks_;
    std::unordered_map<uint64_t, uint32_t> chunkLookup_;
    Document::Position lower_{}, upper_{};
    uint64_t blockCount_ = 0;
    std::unordered_map<int32_t, uint64_t> layerPlaceable_;
    std::unordered_map<int32_t, uint64_t> layerSkipped_;
    std::vector<formats::IBuild::CommandBlock> commandBlocks_;
};

}
