#include "StreamingImport.h"
#include "CommandFormatter.h"
#include "core/Json.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <climits>
#include <map>
#include <unordered_map>

namespace infinite::building {
namespace {

constexpr int32_t horizontalLimit = 30000000;
constexpr int32_t verticalLimit = 4096;
constexpr int32_t minimumProbeY = -60;
constexpr int32_t maximumProbeY = 315;
constexpr int32_t minimumTeleportY = -58;
constexpr int32_t maximumTeleportY = 315;
constexpr int32_t teleportClearanceY = 4;
constexpr int32_t teleportHopBlocks = 64;
constexpr int64_t maximumTeleportHops = 64;
constexpr int32_t slabEdge = StreamingImport::regionSpanChunks * 16; // 48

std::string formatTeleport(int32_t x, int32_t y, int32_t z) {
    return "/tp @s " + std::to_string(x) + ' ' + std::to_string(y) + ' ' + std::to_string(z);
}

void appendTeleportPath(std::vector<std::string>& commands, std::optional<std::pair<int32_t, int32_t>> previousXZ,
    int32_t targetX, int32_t targetY, int32_t targetZ) {
    if (previousXZ) {
        const int64_t dx = int64_t{targetX} - previousXZ->first;
        const int64_t dz = int64_t{targetZ} - previousXZ->second;
        const int64_t maxDelta = std::max(dx < 0 ? -dx : dx, dz < 0 ? -dz : dz);
        if (maxDelta > teleportHopBlocks) {
            const int64_t hops = std::min(maximumTeleportHops, (maxDelta + teleportHopBlocks - 1) / teleportHopBlocks);
            for (int64_t step = 1; step < hops; ++step) {
                const int32_t hopX = static_cast<int32_t>(previousXZ->first + (dx * step) / hops);
                const int32_t hopZ = static_cast<int32_t>(previousXZ->second + (dz * step) / hops);
                commands.push_back(formatTeleport(hopX, targetY, hopZ));
            }
        }
    }
    commands.push_back(formatTeleport(targetX, targetY, targetZ));
}
constexpr int32_t slabHeight = 16;
constexpr int64_t maxFillVolume = 32768;
constexpr int64_t maxTickingAreaChunks = 100;
constexpr int32_t wholeTickingHaloBlocks = 16;
constexpr int32_t regionTickingHaloBlocks = 32;
constexpr size_t phaseCount = static_cast<size_t>(BlockMapper::Phase::DependentAttachment) + 1u;

int32_t floorDiv(int32_t value, int32_t divisor) {
    const int32_t q = value / divisor;
    const int32_t r = value % divisor;
    return (r != 0 && value < 0) ? q - 1 : q;
}

uint64_t regionKey(int32_t rx, int32_t rz) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(rx)) << 32) | static_cast<uint32_t>(rz);
}

size_t slabIndex(int32_t x, int32_t y, int32_t z) {
    return static_cast<size_t>((y * slabEdge + z) * slabEdge + x);
}

std::string formatCuboidCommand(int32_t x0, int32_t y0, int32_t z0,
    int32_t x1, int32_t y1, int32_t z1, const std::string& arg) {
    if (x0 == x1 && y0 == y1 && z0 == z1) {
        return "/setblock " + std::to_string(x0) + ' ' + std::to_string(y0) + ' ' +
            std::to_string(z0) + ' ' + arg;
    }
    return "/fill " + std::to_string(x0) + ' ' + std::to_string(y0) + ' ' + std::to_string(z0) + ' ' +
        std::to_string(x1) + ' ' + std::to_string(y1) + ' ' + std::to_string(z1) + ' ' + arg;
}

void greedyMeshSlab(std::vector<uint32_t>& slab, int32_t baseWx, int32_t baseWy, int32_t baseWz,
    const std::vector<std::string>& argByMergedId, std::vector<std::string>& out) {
    for (int32_t y = 0; y < slabHeight; ++y) {
        for (int32_t z = 0; z < slabEdge; ++z) {
            for (int32_t x = 0; x < slabEdge; ++x) {
                const uint32_t id = slab[slabIndex(x, y, z)];
                if (id == 0u) continue;
                int32_t maxX = x;
                while (maxX + 1 < slabEdge && slab[slabIndex(maxX + 1, y, z)] == id) ++maxX;
                const int64_t lenX = maxX - x + 1;

                int32_t maxZ = z;
                while (maxZ + 1 < slabEdge && lenX * (maxZ - z + 2) <= maxFillVolume) {
                    bool ok = true;
                    for (int32_t cx = x; cx <= maxX; ++cx) {
                        if (slab[slabIndex(cx, y, maxZ + 1)] != id) { ok = false; break; }
                    }
                    if (!ok) break;
                    ++maxZ;
                }
                const int64_t areaXZ = lenX * (maxZ - z + 1);

                int32_t maxY = y;
                while (maxY + 1 < slabHeight && areaXZ * (maxY - y + 2) <= maxFillVolume) {
                    bool ok = true;
                    for (int32_t cz = z; cz <= maxZ && ok; ++cz) {
                        for (int32_t cx = x; cx <= maxX; ++cx) {
                            if (slab[slabIndex(cx, maxY + 1, cz)] != id) { ok = false; break; }
                        }
                    }
                    if (!ok) break;
                    ++maxY;
                }

                for (int32_t cy = y; cy <= maxY; ++cy) {
                    for (int32_t cz = z; cz <= maxZ; ++cz) {
                        for (int32_t cx = x; cx <= maxX; ++cx) slab[slabIndex(cx, cy, cz)] = 0u;
                    }
                }
                out.push_back(formatCuboidCommand(
                    baseWx + x, baseWy + y, baseWz + z,
                    baseWx + maxX, baseWy + maxY, baseWz + maxZ,
                    argByMergedId[id - 1u]));
            }
        }
    }
}

} // namespace

StreamingImport::StreamingImport(std::shared_ptr<const ChunkedBlueprint> blueprint, Document::Position origin,
    std::optional<Document::Position> startPosition, int rotateX, int rotateY)
    : blueprint_(std::move(blueprint)), origin_(origin), startPosition_(startPosition) {
    assert(blueprint_ != nullptr);
    assert(BlockTransform::validAngle(rotateX) && BlockTransform::validAngle(rotateY));
    transform_ = BlockTransform(rotateX, rotateY, blueprint_->minimum(), blueprint_->maximum());
    effOrigin_ = transform_.effectiveOrigin(origin_);
    const auto lower = transform_.anchoredMin();
    const auto upper = transform_.anchoredMax();
    for (size_t axis = 0; axis < 3; ++axis) {
        const int32_t limit = axis == 1 ? verticalLimit : horizontalLimit;
        const int64_t lo = int64_t{origin[axis]} + lower[axis];
        const int64_t hi = int64_t{origin[axis]} + upper[axis];
        if (lo < -limit || hi > limit) throw Error("building_coordinate", "建筑边界超出游戏范围");
    }

    const auto& palette = blueprint_->palette();
    formattedPalette_.resize(palette.size());
    mergedIdByPal_.assign(palette.size(), 0u);
    std::unordered_map<std::string, uint32_t> argLookup;
    argLookup.reserve(palette.size());
    for (size_t i = 0; i < palette.size(); ++i) {
        const auto& p = palette[i];
        if (!p.mapped || p.skipped || p.unsupported) continue;
        const uint16_t rotAux = transform_.rotateAux(p.bedrockId, p.bedrockAux);
        formattedPalette_[i] = placementBlockArgument(p.bedrockId, rotAux);
        auto [it, inserted] = argLookup.emplace(formattedPalette_[i], static_cast<uint32_t>(argByMergedId_.size() + 1u));
        if (inserted) argByMergedId_.push_back(formattedPalette_[i]);
        mergedIdByPal_[i] = it->second;
    }

    std::unordered_map<uint64_t, size_t> bucketMap;
    const auto& chunks = blueprint_->chunks();
    for (uint32_t dirIdx = 0; dirIdx < chunks.size(); ++dirIdx) {
        const auto& meta = chunks[dirIdx];
        const std::array<int32_t, 3> rc = transform_.applyCoord(meta.coord);
        const int32_t rx = floorDiv(rc[0], regionSpanChunks);
        const int32_t rz = floorDiv(rc[2], regionSpanChunks);
        const uint64_t key = regionKey(rx, rz);
        auto [it, inserted] = bucketMap.emplace(key, regions_.size());
        const int32_t wx0 = effOrigin_[0] + rc[0] * 16;
        const int32_t wy0 = effOrigin_[1] + rc[1] * 16;
        const int32_t wz0 = effOrigin_[2] + rc[2] * 16;
        if (inserted) {
            RegionSlice slice;
            slice.rx = rx;
            slice.rz = rz;
            slice.minX = wx0; slice.maxX = wx0 + 15;
            slice.minY = wy0; slice.maxY = wy0 + 15;
            slice.minZ = wz0; slice.maxZ = wz0 + 15;
            regions_.push_back(std::move(slice));
        }
        RegionSlice& slice = regions_[it->second];
        slice.minX = std::min(slice.minX, wx0); slice.maxX = std::max(slice.maxX, wx0 + 15);
        slice.minY = std::min(slice.minY, wy0); slice.maxY = std::max(slice.maxY, wy0 + 15);
        slice.minZ = std::min(slice.minZ, wz0); slice.maxZ = std::max(slice.maxZ, wz0 + 15);
        slice.subchunks.push_back(dirIdx);
        slice.blockCount += meta.blockCount;
    }

    const std::array<int32_t, 3> worldLo{origin[0] + lower[0], origin[1] + lower[1], origin[2] + lower[2]};
    const std::array<int32_t, 3> worldHi{origin[0] + upper[0], origin[1] + upper[1], origin[2] + upper[2]};
    for (RegionSlice& s : regions_) {
        s.minX = std::max(s.minX, worldLo[0]); s.maxX = std::min(s.maxX, worldHi[0]);
        s.minY = std::max(s.minY, worldLo[1]); s.maxY = std::min(s.maxY, worldHi[1]);
        s.minZ = std::max(s.minZ, worldLo[2]); s.maxZ = std::min(s.maxZ, worldHi[2]);
    }

    std::sort(regions_.begin(), regions_.end(), [](const RegionSlice& a, const RegionSlice& b) {
        if (a.rz != b.rz) return a.rz < b.rz;
        return (a.rz & 1) == 0 ? (a.rx < b.rx) : (a.rx > b.rx);
    });
    totalBlocks_ = blueprint_->mappedBlocks();
    if (totalBlocks_ == 0 || regions_.empty())
        throw Error("building_empty", "建筑中没有可放置的方块");

    const int32_t minCx = floorDiv(worldLo[0], 16);
    const int32_t maxCx = floorDiv(worldHi[0], 16);
    const int32_t minCz = floorDiv(worldLo[2], 16);
    const int32_t maxCz = floorDiv(worldHi[2], 16);
    const int64_t chunksX = int64_t{maxCx} - minCx + 1;
    const int64_t chunksZ = int64_t{maxCz} - minCz + 1;
    if (chunksX > 0 && chunksZ > 0 && chunksX * chunksZ <= maxTickingAreaChunks) {
        const bool withHalo = (chunksX + 2) * (chunksZ + 2) <= maxTickingAreaChunks;
        const int32_t pad = withHalo ? wholeTickingHaloBlocks : 0;
        const int32_t loX = std::max(-horizontalLimit, worldLo[0] - pad);
        const int32_t hiX = std::min(horizontalLimit, worldHi[0] + pad);
        const int32_t loZ = std::max(-horizontalLimit, worldLo[2] - pad);
        const int32_t hiZ = std::min(horizontalLimit, worldHi[2] + pad);
        wholeTickingArea_ = std::array<int32_t, 4>{loX, loZ, hiX, hiZ};
    }
}

std::vector<std::string> StreamingImport::compileRegion(size_t regionIndex) const {
    assert(regionIndex < regions_.size());
    const RegionSlice& slice = regions_[regionIndex];
    const auto& palette = blueprint_->palette();
    const auto& chunks = blueprint_->chunks();



    // Group subchunks in this region by rotated Y subchunk coordinate so each Y slab uses only 144 KB RAM.
    std::map<int32_t, std::vector<uint32_t>> byCy;
    for (uint32_t dirIdx : slice.subchunks) byCy[transform_.applyCoord(chunks[dirIdx].coord)[1]].push_back(dirIdx);

    const int32_t baseCx = slice.rx * regionSpanChunks;
    const int32_t baseCz = slice.rz * regionSpanChunks;
    const int32_t baseWx = effOrigin_[0] + baseCx * 16;
    const int32_t baseWz = effOrigin_[2] + baseCz * 16;

    std::array<std::vector<std::string>, phaseCount> phaseCmds;
    std::vector<uint32_t> slab(static_cast<size_t>(slabHeight) * slabEdge * slabEdge, 0u);
    std::vector<ChunkedBlueprint::SubchunkEntry> entries;
    int32_t exactMinX = INT32_MAX, exactMaxX = INT32_MIN;
    int32_t exactMinY = INT32_MAX, exactMaxY = INT32_MIN;
    int32_t exactMinZ = INT32_MAX, exactMaxZ = INT32_MIN;

    for (const auto& [cy, dirs] : byCy) {
        const int32_t baseWy = effOrigin_[1] + cy * 16;
        std::array<bool, phaseCount> phasePresent{};
        std::vector<std::pair<uint32_t, std::vector<ChunkedBlueprint::SubchunkEntry>>> loaded;
        loaded.reserve(dirs.size());
        for (uint32_t dirIdx : dirs) {
            entries.clear();
            blueprint_->readSubchunkSparse(dirIdx, entries);
            const std::array<int32_t, 3> coord = transform_.applyCoord(chunks[dirIdx].coord);
            const int32_t offX = (coord[0] - baseCx) * 16;
            const int32_t offZ = (coord[2] - baseCz) * 16;
            for (const auto& e : entries) {
                const uint32_t mid = mergedIdByPal_[e.paletteId - 1u];
                if (mid == 0u) continue;
                phasePresent[static_cast<size_t>(palette[e.paletteId - 1u].phase)] = true;
                const auto lc = transform_.applyLocal(ChunkedBlueprint::localToCoords(e.localIdx));
                const int32_t wx = baseWx + offX + lc[0];
                const int32_t wy = baseWy + lc[1];
                const int32_t wz = baseWz + offZ + lc[2];
                if (wx < exactMinX) exactMinX = wx;
                if (wx > exactMaxX) exactMaxX = wx;
                if (wy < exactMinY) exactMinY = wy;
                if (wy > exactMaxY) exactMaxY = wy;
                if (wz < exactMinZ) exactMinZ = wz;
                if (wz > exactMaxZ) exactMaxZ = wz;
            }
            loaded.emplace_back(dirIdx, entries);
        }

        for (size_t phase = 0; phase < phaseCount; ++phase) {
            if (!phasePresent[phase]) continue;
            std::fill(slab.begin(), slab.end(), 0u);
            for (const auto& [dirIdx, subEntries] : loaded) {
                const std::array<int32_t, 3> coord = transform_.applyCoord(chunks[dirIdx].coord);
                const int32_t offX = (coord[0] - baseCx) * 16;
                const int32_t offZ = (coord[2] - baseCz) * 16;
                for (const auto& e : subEntries) {
                    const uint32_t mid = mergedIdByPal_[e.paletteId - 1u];
                    if (mid == 0u || static_cast<size_t>(palette[e.paletteId - 1u].phase) != phase) continue;
                    const auto lc = transform_.applyLocal(ChunkedBlueprint::localToCoords(e.localIdx));
                    slab[slabIndex(offX + lc[0], lc[1], offZ + lc[2])] = mid;
                }
            }
            greedyMeshSlab(slab, baseWx, baseWy, baseWz, argByMergedId_, phaseCmds[phase]);
        }
    }

    std::vector<std::string> commands;
    if (regionIndex == 0) {
        commands.push_back("/gamerule sendcommandfeedback false");
        commands.push_back("/gamemode c @s");
    }
    if (exactMinX > exactMaxX) {
        if (regionIndex + 1 == regions_.size()) {
            commands.push_back("/tickingarea remove infinitecz_build");
            commands.push_back("/gamerule sendcommandfeedback true");
        }
        return commands;
    }

    const int32_t probeY = std::clamp(exactMinY, minimumProbeY, maximumProbeY);
    if (wholeTickingArea_) {
        if (regionIndex == 0) {
            const auto& area = *wholeTickingArea_;
            const std::string begin = std::to_string(area[0]) + " " + std::to_string(probeY) + " " + std::to_string(area[1]);
            const std::string end = std::to_string(area[2]) + " " + std::to_string(probeY) + " " + std::to_string(area[3]);
            commands.push_back("/tickingarea remove infinitecz_build");
            commands.push_back("/tickingarea add " + begin + " " + end + " infinitecz_build true");
        }
    } else {
        const int32_t tickMinX = std::max(-horizontalLimit, exactMinX - regionTickingHaloBlocks);
        const int32_t tickMaxX = std::min(horizontalLimit, exactMaxX + regionTickingHaloBlocks);
        const int32_t tickMinZ = std::max(-horizontalLimit, exactMinZ - regionTickingHaloBlocks);
        const int32_t tickMaxZ = std::min(horizontalLimit, exactMaxZ + regionTickingHaloBlocks);
        const std::string begin = std::to_string(tickMinX) + " " + std::to_string(probeY) + " " + std::to_string(tickMinZ);
        const std::string end = std::to_string(tickMaxX) + " " + std::to_string(probeY) + " " + std::to_string(tickMaxZ);
        commands.push_back("/tickingarea remove infinitecz_build");
        commands.push_back("/tickingarea add " + begin + " " + end + " infinitecz_build true");
    }

    const int32_t targetX = exactMinX + (exactMaxX - exactMinX) / 2;
    const int32_t targetZ = exactMinZ + (exactMaxZ - exactMinZ) / 2;
    const int32_t targetY = std::clamp(exactMaxY + teleportClearanceY, minimumTeleportY, maximumTeleportY);
    std::optional<std::pair<int32_t, int32_t>> previousXZ;
    if (regionIndex > 0) {
        const RegionSlice& prev = regions_[regionIndex - 1];
        previousXZ = std::pair<int32_t, int32_t>{prev.minX + (prev.maxX - prev.minX) / 2,
            prev.minZ + (prev.maxZ - prev.minZ) / 2};
    } else if (startPosition_) {
        previousXZ = std::pair<int32_t, int32_t>{(*startPosition_)[0], (*startPosition_)[2]};
    }
    appendTeleportPath(commands, previousXZ, targetX, targetY, targetZ);

    for (std::vector<std::string>& bucket : phaseCmds) {
        commands.insert(commands.end(),
            std::make_move_iterator(bucket.begin()), std::make_move_iterator(bucket.end()));
    }
    if (regionIndex + 1 == regions_.size()) {
        commands.push_back("/tickingarea remove infinitecz_build");
        commands.push_back("/gamerule sendcommandfeedback true");
    }
    return commands;
}

std::vector<Placement> StreamingImport::collectAllPlacements() const {
    const auto& palette = blueprint_->palette();
    std::vector<Placement> out;
    out.reserve(static_cast<size_t>(totalBlocks_));
    std::vector<ChunkedBlueprint::SubchunkEntry> entries;
    for (const RegionSlice& slice : regions_) {
        for (uint32_t dirIdx : slice.subchunks) {
            const auto& meta = blueprint_->chunks()[dirIdx];
            const std::array<int32_t, 3> rc = transform_.applyCoord(meta.coord);
            const int32_t bx = effOrigin_[0] + rc[0] * 16;
            const int32_t by = effOrigin_[1] + rc[1] * 16;
            const int32_t bz = effOrigin_[2] + rc[2] * 16;
            blueprint_->readSubchunkSparse(dirIdx, entries);
            for (const auto& e : entries) {
                const auto& pe = palette[e.paletteId - 1u];
                if (!pe.mapped || pe.skipped || pe.unsupported) continue;
                const auto lc = transform_.applyLocal(ChunkedBlueprint::localToCoords(e.localIdx));
                out.push_back({{bx + lc[0], by + lc[1], bz + lc[2]},
                    formattedPalette_[e.paletteId - 1u], pe.phase});
            }
        }
    }
    return out;
}

}
