#pragma once

#include "BlockTransform.h"
#include "ChunkedBlueprint.h"
#include "ConstructionPlan.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace infinite::building {

class StreamingImport {
public:
    static constexpr int32_t regionSpanChunks = 3; // 3x3 chunks = 48x48 blocks

    struct RegionSlice {
        int32_t rx = 0, rz = 0;
        int32_t minX = 0, maxX = 0, minY = 0, maxY = 0, minZ = 0, maxZ = 0;
        std::vector<uint32_t> subchunks;
        uint64_t blockCount = 0;
    };

    StreamingImport(std::shared_ptr<const ChunkedBlueprint> blueprint, Document::Position origin,
        std::optional<Document::Position> startPosition = std::nullopt,
        int rotateX = 0, int rotateY = 0);

    size_t regionCount() const { return regions_.size(); }
    uint64_t totalBlocks() const { return totalBlocks_; }
    const RegionSlice& region(size_t index) const { return regions_[index]; }
    Document::Position origin() const { return origin_; }

    // Compiles a single 48x48 region into /gamerule + /tickingarea + /tp + cuboid /fill & /setblock commands.
    std::vector<std::string> compileRegion(size_t regionIndex) const;

    // Collects all placements for small blueprints (used by UndoCapture when totalBlocks <= 16384).
    std::vector<Placement> collectAllPlacements() const;

private:
    std::shared_ptr<const ChunkedBlueprint> blueprint_;
    Document::Position origin_{};
    Document::Position effOrigin_{};
    BlockTransform transform_{};
    std::optional<Document::Position> startPosition_;
    std::vector<std::string> formattedPalette_;
    std::vector<uint32_t> mergedIdByPal_;
    std::vector<std::string> argByMergedId_;
    std::vector<RegionSlice> regions_;
    std::optional<std::array<int32_t, 4>> wholeTickingArea_;
    uint64_t totalBlocks_ = 0;
};

}
