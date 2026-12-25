#include "ChunkedBlueprint.h"
#include "infinite_rust_formats.h"
#include "services/ProjectionPrinter.h"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace infinite::building {
namespace {

void readFullPread(int fd, uint8_t* dst, size_t len, uint64_t offset) {
    size_t done = 0;
    while (done < len) {
        const ssize_t got = pread(fd, dst + done, len - done, static_cast<off_t>(offset + done));
        if (got <= 0) throw Error("building_spool", "读取分块缓存文件失败");
        done += static_cast<size_t>(got);
    }
}

} // namespace

ChunkedBlueprint::~ChunkedBlueprint() {
    if (fd_ >= 0) close(fd_);
    if (ownsFile_ && !path_.empty()) {
        std::error_code ec;
        std::filesystem::remove(path_, ec);
    }
}

int32_t ChunkedBlueprint::floorDiv16(int32_t value) {
    int32_t q = value / subchunkEdge;
    if (value % subchunkEdge < 0) --q;
    return q;
}

uint64_t ChunkedBlueprint::packSubchunkCoord(int32_t cx, int32_t cy, int32_t cz) {
    constexpr uint64_t mask = (1ULL << 21) - 1ULL;
    const uint64_t ux = static_cast<uint64_t>(int64_t{cx} + (1LL << 20)) & mask;
    const uint64_t uy = static_cast<uint64_t>(int64_t{cy} + (1LL << 20)) & mask;
    const uint64_t uz = static_cast<uint64_t>(int64_t{cz} + (1LL << 20)) & mask;
    return (ux << 42) | (uy << 21) | uz;
}

std::array<int32_t, 3> ChunkedBlueprint::localToCoords(uint16_t localIdx) {
    return {
        static_cast<int32_t>(localIdx & 15u),
        static_cast<int32_t>((localIdx >> 8) & 15u),
        static_cast<int32_t>((localIdx >> 4) & 15u)
    };
}

uint16_t ChunkedBlueprint::coordsToLocal(int32_t lx, int32_t ly, int32_t lz) {
    assert(lx >= 0 && lx < 16 && ly >= 0 && ly < 16 && lz >= 0 && lz < 16);
    return static_cast<uint16_t>((ly << 8) | (lz << 4) | lx);
}

Document::Position ChunkedBlueprint::dimensions() const {
    if (blockCount_ == 0) return {0, 0, 0};
    return {
        static_cast<int32_t>(int64_t{upper_[0]} - lower_[0] + 1),
        static_cast<int32_t>(int64_t{upper_[1]} - lower_[1] + 1),
        static_cast<int32_t>(int64_t{upper_[2]} - lower_[2] + 1)
    };
}

std::optional<uint32_t> ChunkedBlueprint::findChunk(int32_t cx, int32_t cy, int32_t cz) const {
    const auto it = chunkLookup_.find(packSubchunkCoord(cx, cy, cz));
    if (it == chunkLookup_.end()) return std::nullopt;
    return it->second;
}

void ChunkedBlueprint::readSubchunkDense(uint32_t dirIndex, std::array<uint32_t, subchunkVolume>& outGrid) const {
    assert(dirIndex < chunks_.size());
    const ChunkMeta& meta = chunks_[dirIndex];
    if (meta.byteLength < 3u) { outGrid.fill(0u); return; }
    // Reuse a thread-local staging buffer to avoid per-subchunk heap allocations during mesh builds.
    thread_local std::vector<uint8_t> raw;
    raw.resize(meta.byteLength);
    readFullPread(fd_, raw.data(), raw.size(), meta.fileOffset);
    IrError err{};
    if (!ir_cbs_decode_subchunk_dense(raw.data(), raw.size(), outGrid.data(), &err)) {
        throw Error(err.code, err.message);
    }
}

void ChunkedBlueprint::readSubchunkSparse(uint32_t dirIndex, std::vector<SubchunkEntry>& out) const {
    assert(dirIndex < chunks_.size());
    out.clear();
    const ChunkMeta& meta = chunks_[dirIndex];
    if (meta.byteLength < 3u) return;
    thread_local std::vector<uint8_t> raw;
    thread_local std::array<uint16_t, subchunkVolume> indices;
    thread_local std::array<uint32_t, subchunkVolume> palette;
    raw.resize(meta.byteLength);
    readFullPread(fd_, raw.data(), raw.size(), meta.fileOffset);
    size_t count = 0;
    IrError err{};
    if (!ir_cbs_decode_subchunk_sparse(raw.data(), raw.size(), indices.data(), palette.data(), &count, &err)) {
        throw Error(err.code, err.message);
    }
    out.reserve(count);
    for (size_t i = 0; i < count; ++i) out.push_back({indices[i], palette[i]});
}

Json ChunkedBlueprint::materialReport() const {
    Json result = object();
    cJSON_AddNumberToObject(result.get(), "mappedBlocks", static_cast<double>(mappedBlocks_));
    cJSON_AddNumberToObject(result.get(), "skippedBlocks", static_cast<double>(skippedBlocks_));
    cJSON_AddNumberToObject(result.get(), "unsupportedBlocks", static_cast<double>(unsupportedBlocks_));
    cJSON* rows = cJSON_AddArrayToObject(result.get(), "materials");
    std::vector<size_t> order;
    order.reserve(palette_.size());
    for (size_t i = 0; i < palette_.size(); ++i) {
        if (palette_[i].count > 0) order.push_back(i);
    }
    std::sort(order.begin(), order.end(), [this](size_t a, size_t b) {
        if (palette_[a].count != palette_[b].count) return palette_[a].count > palette_[b].count;
        return palette_[a].identifier < palette_[b].identifier;
    });
    for (size_t idx : order) {
        const PaletteEntry& entry = palette_[idx];
        cJSON* row = cJSON_CreateObject();
        cJSON_AddItemToArray(rows, row);
        setString(row, "source", entry.identifier);
        setString(row, "states", entry.states);
        cJSON_AddNumberToObject(row, "sourceAux", entry.aux);
        cJSON_AddBoolToObject(row, "native", entry.native);
        cJSON_AddNumberToObject(row, "count", static_cast<double>(entry.count));
        if (entry.unsupported) {
            setString(row, "status", "unsupported");
            continue;
        }
        setString(row, "status", entry.skipped ? "skipped" : "mapped");
        setString(row, "target", entry.bedrockId);
        cJSON_AddNumberToObject(row, "aux", entry.bedrockAux);
        cJSON_AddNumberToObject(row, "phase", static_cast<unsigned>(entry.phase));
    }
    return result;
}

std::shared_ptr<const ChunkedBlueprint> ChunkedBlueprint::fromDocument(const Document& doc,
    const BlockMapper& mapper, const std::filesystem::path& spoolPath, std::string displayName) {
    const std::string title = doc.name().empty() ? std::move(displayName) : doc.name();
    ChunkedBlueprintBuilder builder(spoolPath, doc.format(), title, mapper);
    doc.visit([&](const Document::Block& block) {
        const uint32_t pal = builder.internPalette(block.identifier, block.states, block.aux, block.native);
        if (pal != 0u) builder.setBlock(block.position[0], block.position[1], block.position[2], pal);
    });
    return builder.finish();
}

}
