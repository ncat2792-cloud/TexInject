#include "ChunkedBlueprint.h"
#include "infinite_rust_formats.h"
#include "services/ProjectionPrinter.h"
#include <algorithm>
#include <cassert>
#include <climits>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace infinite::building {
namespace {

constexpr char spoolMagic[8]{'C', 'B', 'S', '1', 0, 0, 0, 0};
constexpr size_t spoolWriteBufferBytes = 256U * 1024U;

bool isAirIdentifier(std::string_view id) {
    return id.empty() || id == "air" || id == "minecraft:air" ||
        id == "minecraft:cave_air" || id == "minecraft:void_air";
}

size_t hashCombine(size_t seed, size_t value) {
    return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
}

#pragma pack(push, 1)
struct SpillHeader {
    int32_t cx, cy, cz;
    uint16_t count;
};
struct SpillEntry {
    uint16_t localIdx;
    uint32_t paletteId;
};
#pragma pack(pop)

} // namespace

size_t ChunkedBlueprintBuilder::PaletteKeyHash::operator()(const PaletteKey& k) const noexcept {
    size_t h = std::hash<std::string>{}(k.identifier);
    h = hashCombine(h, std::hash<std::string>{}(k.states));
    h = hashCombine(h, static_cast<size_t>(k.aux) | (k.native ? 0x10000u : 0u));
    return h;
}

ChunkedBlueprintBuilder::ChunkedBlueprintBuilder(std::filesystem::path spoolPath, std::string format,
    std::string name, const BlockMapper& mapper)
    : spoolPath_(std::move(spoolPath)), format_(std::move(format)), name_(std::move(name)),
      mapper_(mapper), spoolIoBuf_(spoolWriteBufferBytes) {
    if (spoolPath_.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(spoolPath_.parent_path(), ec);
    }
    spoolFile_ = std::fopen(spoolPath_.c_str(), "wb");
    if (!spoolFile_) throw Error("building_spool", "无法创建建筑分块缓存文件");
    std::setvbuf(spoolFile_, reinterpret_cast<char*>(spoolIoBuf_.data()), _IOFBF, spoolIoBuf_.size());
    if (std::fwrite(spoolMagic, 1, sizeof(spoolMagic), spoolFile_) != sizeof(spoolMagic))
        throw Error("building_spool", "写入分块缓存头失败");
    spoolOffset_ = sizeof(spoolMagic);
    encodeScratch_.reserve(ChunkedBlueprint::subchunkVolume * 6u + 16u);
    lower_ = {INT32_MAX, INT32_MAX, INT32_MAX};
    upper_ = {INT32_MIN, INT32_MIN, INT32_MIN};
}

ChunkedBlueprintBuilder::~ChunkedBlueprintBuilder() {
    if (spoolFile_) std::fclose(spoolFile_);
    cleanupTempFiles();
    if (!finished_ && !spoolPath_.empty()) {
        std::error_code ec;
        std::filesystem::remove(spoolPath_, ec);
    }
}

void ChunkedBlueprintBuilder::cleanupTempFiles() {
    for (size_t i = 0; i < spillBucketCount; ++i) {
        if (spillFiles_[i]) {
            std::fclose(spillFiles_[i]);
            spillFiles_[i] = nullptr;
        }
        if (spillUsed_[i] && !spillPaths_[i].empty()) {
            std::error_code ec;
            std::filesystem::remove(spillPaths_[i], ec);
            spillUsed_[i] = false;
        }
    }
}

uint32_t ChunkedBlueprintBuilder::internPalette(std::string_view identifier, std::string_view states,
    uint16_t aux, bool native) {
    if (isAirIdentifier(identifier)) return 0u;
    PaletteKey key{std::string(identifier), std::string(states), aux, native};
    const auto found = paletteLookup_.find(key);
    if (found != paletteLookup_.end()) return found->second;

    ChunkedBlueprint::PaletteEntry entry;
    entry.identifier = key.identifier;
    entry.states = key.states;
    entry.aux = aux;
    entry.native = native;
    entry.bedrockId = key.identifier;
    entry.bedrockAux = aux;
    try {
        const BlockMapper::Spec spec = mapper_.map({{}, entry.identifier, entry.states, aux, native});
        entry.phase = spec.phase;
        entry.stateful = spec.stateful;
        if (spec.phase == BlockMapper::Phase::Clear) {
            entry.skipped = true;
        } else {
            if (!spec.identifier.empty()) {
                entry.bedrockId = spec.identifier;
                entry.bedrockAux = spec.aux;
            }
            entry.mapped = true;
        }
    } catch (const Error& error) {
        if (error.code != "building_mapping") throw;
        entry.unsupported = true;
    }
    entry.shape = projectionBlockShape(entry.bedrockId, entry.bedrockAux, entry.states);
    entry.canonical = canonicalizeProjectionBlock(entry.bedrockId, entry.bedrockAux);
    entry.fallbackTint = projectionFallbackTint(entry.bedrockId, entry.bedrockAux);
    entry.placeable = ProjectionPrinter::isPlaceable(entry.canonical.name);

    const uint32_t id = static_cast<uint32_t>(palette_.size() + 1u);
    palette_.push_back(std::move(entry));
    paletteLookup_.emplace(std::move(key), id);
    return id;
}

void ChunkedBlueprintBuilder::setBlock(int32_t x, int32_t y, int32_t z, uint32_t paletteId) {
    const int32_t cx = ChunkedBlueprint::floorDiv16(x);
    const int32_t cy = ChunkedBlueprint::floorDiv16(y);
    const int32_t cz = ChunkedBlueprint::floorDiv16(z);
    const uint64_t key = ChunkedBlueprint::packSubchunkCoord(cx, cy, cz);
    ActiveSubchunk* subPtr = (cachedChunk_ != nullptr && cachedChunkKey_ == key) ? cachedChunk_ : nullptr;
    if (!subPtr) {
        auto it = active_.find(key);
        if (it == active_.end()) {
            if (paletteId == 0u && monotoneY_ && !usedSpill_) return;
            if (active_.size() >= maxActiveSubchunks) spillAllActive();
            auto chunk = std::make_unique<ActiveSubchunk>();
            chunk->coord = {cx, cy, cz};
            it = active_.emplace(key, std::move(chunk)).first;
        }
        subPtr = it->second.get();
        cachedChunkKey_ = key;
        cachedChunk_ = subPtr;
    }
    const uint16_t localIdx = ChunkedBlueprint::coordsToLocal(x - cx * 16, y - cy * 16, z - cz * 16);
    subPtr->touched[localIdx >> 6] |= (1ULL << (localIdx & 63u));
    const uint32_t prev = subPtr->grid[localIdx];
    if (prev == paletteId) return;
    if (prev == 0u && paletteId != 0u) ++subPtr->nonAirCount;
    else if (prev != 0u && paletteId == 0u) --subPtr->nonAirCount;
    subPtr->grid[localIdx] = paletteId;
}

void ChunkedBlueprintBuilder::writeSubchunkToSpool(const std::array<int32_t, 3>& coord,
    const std::array<uint32_t, ChunkedBlueprint::subchunkVolume>& grid, uint16_t nonAirCount) {
    if (nonAirCount == 0u) return;
    const bool narrow = palette_.size() <= 65534u;
    struct EncodedGuard {
        IrBytes bytes{};
        ~EncodedGuard() { ir_bytes_free(bytes); }
    } encoded;
    IrError err{};
    if (!ir_cbs_encode_subchunk(grid.data(), nonAirCount, narrow, &encoded.bytes, &err)) {
        throw Error(err.code, err.message);
    }
    const uint64_t offset = spoolOffset_;
    if (std::fwrite(encoded.bytes.ptr, 1, encoded.bytes.len, spoolFile_) != encoded.bytes.len)
        throw Error("building_spool", "写入分块数据失败");
    spoolOffset_ += encoded.bytes.len;

    const uint32_t dirIdx = static_cast<uint32_t>(chunks_.size());
    chunks_.push_back({coord, offset, static_cast<uint32_t>(encoded.bytes.len),
        nonAirCount, encoded.bytes.ptr[0]});
    chunkLookup_.emplace(ChunkedBlueprint::packSubchunkCoord(coord[0], coord[1], coord[2]), dirIdx);

    const int32_t baseX = coord[0] * 16;
    const int32_t baseY = coord[1] * 16;
    const int32_t baseZ = coord[2] * 16;
    std::array<uint64_t, 16> localPlaceable{};
    std::array<uint64_t, 16> localSkipped{};
    for (size_t i = 0; i < ChunkedBlueprint::subchunkVolume; ++i) {
        const uint32_t pal = grid[i];
        if (pal == 0u) continue;
        const uint32_t ly = static_cast<uint32_t>((i >> 8) & 15u);
        const int32_t wx = baseX + static_cast<int32_t>(i & 15u);
        const int32_t wy = baseY + static_cast<int32_t>(ly);
        const int32_t wz = baseZ + static_cast<int32_t>((i >> 4) & 15u);
        if (wx < lower_[0]) lower_[0] = wx;
        if (wx > upper_[0]) upper_[0] = wx;
        if (wy < lower_[1]) lower_[1] = wy;
        if (wy > upper_[1]) upper_[1] = wy;
        if (wz < lower_[2]) lower_[2] = wz;
        if (wz > upper_[2]) upper_[2] = wz;
        ChunkedBlueprint::PaletteEntry& entry = palette_[pal - 1u];
        ++entry.count;
        if (entry.placeable) ++localPlaceable[ly];
        else ++localSkipped[ly];
        ++blockCount_;
    }
    for (uint32_t ly = 0; ly < 16u; ++ly) {
        const int32_t wy = baseY + static_cast<int32_t>(ly);
        if (localPlaceable[ly] != 0u) layerPlaceable_[wy] += localPlaceable[ly];
        if (localSkipped[ly] != 0u) layerSkipped_[wy] += localSkipped[ly];
    }
}

void ChunkedBlueprintBuilder::flushCompletedYSlice(int32_t completedCy) {
    if (!monotoneY_ || usedSpill_) return;
    cachedChunk_ = nullptr;
    cachedChunkKey_ = UINT64_MAX;
    for (auto it = active_.begin(); it != active_.end();) {
        if (it->second->coord[1] <= completedCy) {
            writeSubchunkToSpool(it->second->coord, it->second->grid, it->second->nonAirCount);
            it = active_.erase(it);
        } else {
            ++it;
        }
    }
}

void ChunkedBlueprintBuilder::flushSubchunk(int32_t cx, int32_t cy, int32_t cz) {
    if (usedSpill_) return;
    const uint64_t key = ChunkedBlueprint::packSubchunkCoord(cx, cy, cz);
    const auto it = active_.find(key);
    if (it == active_.end()) return;
    if (cachedChunkKey_ == key) {
        cachedChunk_ = nullptr;
        cachedChunkKey_ = UINT64_MAX;
    }
    writeSubchunkToSpool(it->second->coord, it->second->grid, it->second->nonAirCount);
    active_.erase(it);
}

void ChunkedBlueprintBuilder::spillAllActive() {
    usedSpill_ = true;
    cachedChunk_ = nullptr;
    cachedChunkKey_ = UINT64_MAX;
    std::vector<SpillEntry> entries;
    entries.reserve(ChunkedBlueprint::subchunkVolume);
    for (const auto& [key, ptr] : active_) {
        const size_t bucket = static_cast<size_t>((key * 11400714819323198485ULL) >> 58) & (spillBucketCount - 1u);
        if (!spillFiles_[bucket]) {
            spillPaths_[bucket] = spoolPath_.string() + ".spill." + std::to_string(bucket);
            spillFiles_[bucket] = std::fopen(spillPaths_[bucket].c_str(), "wb");
            if (!spillFiles_[bucket]) throw Error("building_spool", "无法创建临时溢出分片");
            spillUsed_[bucket] = true;
        }
        entries.clear();
        for (size_t word = 0; word < ptr->touched.size(); ++word) {
            uint64_t bits = ptr->touched[word];
            while (bits != 0ULL) {
                const unsigned bit = static_cast<unsigned>(__builtin_ctzll(bits));
                const uint16_t localIdx = static_cast<uint16_t>((word << 6) | bit);
                entries.push_back({localIdx, ptr->grid[localIdx]});
                bits &= bits - 1ULL;
            }
        }
        if (entries.empty()) continue;
        const SpillHeader hdr{ptr->coord[0], ptr->coord[1], ptr->coord[2], static_cast<uint16_t>(entries.size())};
        if (std::fwrite(&hdr, sizeof(hdr), 1, spillFiles_[bucket]) != 1 ||
            std::fwrite(entries.data(), sizeof(SpillEntry), entries.size(), spillFiles_[bucket]) != entries.size())
            throw Error("building_spool", "写入临时溢出分片失败");
    }
    active_.clear();
}

void ChunkedBlueprintBuilder::mergeSpillBuckets() {
    spillAllActive();
    for (size_t b = 0; b < spillBucketCount; ++b) {
        if (spillFiles_[b]) {
            std::fclose(spillFiles_[b]);
            spillFiles_[b] = nullptr;
        }
    }
    std::vector<SpillEntry> entries;
    for (size_t b = 0; b < spillBucketCount; ++b) {
        if (!spillUsed_[b]) continue;
        FILE* in = std::fopen(spillPaths_[b].c_str(), "rb");
        if (!in) throw Error("building_spool", "无法读取临时溢出分片");
        std::unordered_map<uint64_t, std::unique_ptr<ActiveSubchunk>> merged;
        SpillHeader hdr{};
        while (std::fread(&hdr, sizeof(hdr), 1, in) == 1) {
            entries.resize(hdr.count);
            if (hdr.count > 0 && std::fread(entries.data(), sizeof(SpillEntry), hdr.count, in) != hdr.count) {
                std::fclose(in);
                throw Error("building_spool", "临时溢出分片损坏");
            }
            const uint64_t key = ChunkedBlueprint::packSubchunkCoord(hdr.cx, hdr.cy, hdr.cz);
            auto it = merged.find(key);
            if (it == merged.end()) {
                auto sub = std::make_unique<ActiveSubchunk>();
                sub->coord = {hdr.cx, hdr.cy, hdr.cz};
                it = merged.emplace(key, std::move(sub)).first;
            }
            ActiveSubchunk& sub = *it->second;
            for (const SpillEntry& e : entries) {
                if (e.localIdx >= ChunkedBlueprint::subchunkVolume) continue;
                const uint32_t prev = sub.grid[e.localIdx];
                if (prev == e.paletteId) continue;
                if (prev == 0u && e.paletteId != 0u) ++sub.nonAirCount;
                else if (prev != 0u && e.paletteId == 0u) --sub.nonAirCount;
                sub.grid[e.localIdx] = e.paletteId;
            }
        }
        std::fclose(in);
        std::error_code ec;
        std::filesystem::remove(spillPaths_[b], ec);
        spillUsed_[b] = false;
        for (const auto& [key, ptr] : merged) {
            writeSubchunkToSpool(ptr->coord, ptr->grid, ptr->nonAirCount);
        }
    }
}

std::shared_ptr<const ChunkedBlueprint> ChunkedBlueprintBuilder::finish() {
    if (usedSpill_) {
        mergeSpillBuckets();
    } else {
        for (const auto& [key, ptr] : active_) {
            writeSubchunkToSpool(ptr->coord, ptr->grid, ptr->nonAirCount);
        }
        active_.clear();
    }
    if (std::fflush(spoolFile_) != 0 || std::fclose(spoolFile_) != 0) {
        spoolFile_ = nullptr;
        throw Error("building_spool", "关闭分块缓存文件失败");
    }
    spoolFile_ = nullptr;
    if (blockCount_ == 0) {
        std::error_code ec;
        std::filesystem::remove(spoolPath_, ec);
        throw Error("building_empty", "建筑中没有非空气方块");
    }

    const int fd = open(spoolPath_.c_str(), O_RDONLY);
    if (fd < 0) throw Error("building_spool", "无法重新打开分块缓存文件");

    std::shared_ptr<ChunkedBlueprint> out(new ChunkedBlueprint());
    out->path_ = spoolPath_;
    out->fd_ = fd;
    out->ownsFile_ = true;
    out->format_ = std::move(format_);
    out->name_ = std::move(name_);
    out->lower_ = lower_;
    out->upper_ = upper_;
    out->sourceOrigin_ = sourceOrigin_;
    out->blockCount_ = blockCount_;
    for (const ChunkedBlueprint::PaletteEntry& entry : palette_) {
        if (entry.unsupported) out->unsupportedBlocks_ += entry.count;
        else if (entry.skipped) out->skippedBlocks_ += entry.count;
        else out->mappedBlocks_ += entry.count;
    }
    out->palette_ = std::move(palette_);
    out->chunks_ = std::move(chunks_);
    out->chunkLookup_ = std::move(chunkLookup_);
    out->layerPlaceable_ = std::move(layerPlaceable_);
    out->layerSkipped_ = std::move(layerSkipped_);
    out->commandBlocks_ = std::move(commandBlocks_);
    finished_ = true;
    return out;
}

}
