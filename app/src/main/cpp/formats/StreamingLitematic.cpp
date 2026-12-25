#include "StreamingParsers.h"
#include "core/Json.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <vector>

namespace infinite::formats::detail {
namespace {

constexpr const char* kErr = "litematic_file";
constexpr size_t kWordBatch = 4096;

struct TempLongFile {
    std::filesystem::path path;
    FILE* file = nullptr;
    uint64_t wordCount = 0;

    void create(const std::filesystem::path& p) {
        path = p;
        file = std::fopen(path.c_str(), "w+b");
        if (!file) throw Error(kErr, "无法创建 Litematic 流式临时文件");
    }
    ~TempLongFile() {
        if (file) std::fclose(file);
        if (!path.empty()) {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    }
    TempLongFile() = default;
    TempLongFile(const TempLongFile&) = delete;
    TempLongFile& operator=(const TempLongFile&) = delete;
};

struct PaletteEntryRaw {
    std::string name;
    std::string states;
};

std::array<int32_t, 3> readVec3Compound(ByteReader& r) {
    std::array<int32_t, 3> out{0, 0, 0};
    for (;;) {
        const uint8_t tag = r.readU8(kErr);
        if (tag == 0) break;
        const std::string key = r.readNbtString(kErr);
        if (tag == 3 && key == "x") out[0] = r.readBEI32(kErr);
        else if (tag == 3 && key == "y") out[1] = r.readBEI32(kErr);
        else if (tag == 3 && key == "z") out[2] = r.readBEI32(kErr);
        else r.skipNbtTag(tag, kErr);
    }
    return out;
}

PaletteEntryRaw readBlockStateCompound(ByteReader& r) {
    PaletteEntryRaw entry;
    std::vector<std::pair<std::string, std::string>> props;
    for (;;) {
        const uint8_t tag = r.readU8(kErr);
        if (tag == 0) break;
        const std::string key = r.readNbtString(kErr);
        if (key == "Name" && tag == 8) {
            entry.name = r.readNbtString(kErr);
        } else if (key == "Properties" && tag == 10) {
            for (;;) {
                const uint8_t pTag = r.readU8(kErr);
                if (pTag == 0) break;
                const std::string pKey = r.readNbtString(kErr);
                if (pTag == 8) props.emplace_back(pKey, r.readNbtString(kErr));
                else r.skipNbtTag(pTag, kErr);
            }
        } else {
            r.skipNbtTag(tag, kErr);
        }
    }
    if (!props.empty()) {
        entry.states.push_back('[');
        for (size_t i = 0; i < props.size(); ++i) {
            if (i > 0) entry.states.push_back(',');
            entry.states += props[i].first;
            entry.states.push_back('=');
            entry.states += props[i].second;
        }
        entry.states.push_back(']');
    }
    return entry;
}

std::vector<PaletteEntryRaw> readPaletteList(ByteReader& r) {
    const uint8_t childType = r.readU8(kErr);
    const int32_t count = r.readBEI32(kErr);
    if (childType != 10u || count <= 0 || count > 65536) throw Error(kErr, "Litematic 调色板无效");
    std::vector<PaletteEntryRaw> out;
    out.reserve(static_cast<size_t>(count));
    for (int32_t i = 0; i < count; ++i) out.push_back(readBlockStateCompound(r));
    return out;
}

uint32_t bitsForPalette(size_t paletteSize) {
    if (paletteSize <= 1u) return 2u;
    const uint32_t width = static_cast<uint32_t>(std::bit_width(paletteSize - 1u));
    return std::max(width, 2u);
}

uint64_t expectedWordCount(uint64_t volume, uint32_t bits) {
    const uint64_t full = (volume / 64ULL) * bits;
    const uint64_t tailBits = (volume % 64ULL) * bits;
    return full + (tailBits + 63ULL) / 64ULL;
}

void unpackBlockStatesStream(ByteReader& source, uint64_t wordCount,
    const std::array<int32_t, 3>& position, const std::array<int32_t, 3>& signedSize,
    const std::vector<PaletteEntryRaw>& palette, bool allowMonotoneFlush,
    building::ChunkedBlueprintBuilder& builder) {
    std::array<int32_t, 3> minimum = position;
    std::array<int32_t, 3> dims{};
    uint64_t volume = 1;
    for (size_t axis = 0; axis < 3; ++axis) {
        const int64_t s = signedSize[axis];
        const int64_t extent = std::abs(s);
        if (extent <= 0 || extent > INT32_MAX || static_cast<uint64_t>(extent) > streamingMaxVoxels / volume)
            throw Error(kErr, "Litematic 区域尺寸无效或超过十亿体素上限");
        dims[axis] = static_cast<int32_t>(extent);
        if (s < 0) minimum[axis] = static_cast<int32_t>(int64_t{minimum[axis]} + s + 1);
        volume *= static_cast<uint64_t>(extent);
    }

    const uint32_t bits = bitsForPalette(palette.size());
    const uint64_t mask = (1ULL << bits) - 1ULL;
    if (wordCount != expectedWordCount(volume, bits)) throw Error(kErr, "Litematic BlockStates 长度不匹配");

    std::vector<uint32_t> palMap(palette.size(), 0u);
    for (size_t i = 0; i < palette.size(); ++i)
        palMap[i] = builder.internPalette(palette[i].name, palette[i].states, 0, false);

    if (allowMonotoneFlush) builder.setMonotoneY(true);

    std::vector<uint8_t> rawBuf(kWordBatch * 8u);
    uint64_t wordsRemaining = wordCount;
    size_t bufWordPos = 0, bufWordCount = 0;
    auto nextWord = [&]() -> uint64_t {
        if (bufWordPos == bufWordCount) {
            if (wordsRemaining == 0) throw Error(kErr, "Litematic BlockStates 提前截断");
            const size_t take = static_cast<size_t>(std::min<uint64_t>(wordsRemaining, kWordBatch));
            source.readExact(rawBuf.data(), take * 8u, kErr);
            wordsRemaining -= take;
            bufWordPos = 0;
            bufWordCount = take;
        }
        const uint8_t* p = rawBuf.data() + bufWordPos * 8u;
        ++bufWordPos;
        return (uint64_t{p[0]} << 56) | (uint64_t{p[1]} << 48) | (uint64_t{p[2]} << 40) | (uint64_t{p[3]} << 32) |
               (uint64_t{p[4]} << 24) | (uint64_t{p[5]} << 16) | (uint64_t{p[6]} << 8) | uint64_t{p[7]};
    };

    uint32_t freeBits = 64u;
    uint64_t word = nextWord();
    const int32_t width = dims[0], length = dims[2];
    int32_t lx = 0, ly = 0, lz = 0;
    int32_t lastCy = building::ChunkedBlueprint::floorDiv16(minimum[1]);

    for (uint64_t idx = 0; idx < volume; ++idx) {
        uint64_t palIdx = word & mask;
        if (freeBits < bits) {
            const uint32_t lowBits = freeBits;
            word = nextWord();
            palIdx |= (word << lowBits) & mask;
            freeBits += 64u;
            word >>= (bits - lowBits);
        } else {
            word >>= bits;
        }
        freeBits -= bits;
        if (palIdx >= palMap.size()) throw Error(kErr, "Litematic 方块调色板索引越界");
        const uint32_t pal = palMap[static_cast<size_t>(palIdx)];
        if (pal != 0u || !allowMonotoneFlush) {
            builder.setBlock(minimum[0] + lx, minimum[1] + ly, minimum[2] + lz, pal);
        }
        if (++lx == width) {
            lx = 0;
            if (++lz == length) {
                lz = 0;
                ++ly;
                if (allowMonotoneFlush) {
                    const int32_t cy = building::ChunkedBlueprint::floorDiv16(minimum[1] + ly);
                    if (cy != lastCy) {
                        builder.flushCompletedYSlice(lastCy);
                        lastCy = cy;
                    }
                }
            }
        }
    }
    if (wordsRemaining > 0) source.skip(wordsRemaining * 8ULL, kErr);
}

void parseRegionCompound(ByteReader& r, const std::filesystem::path& spoolBase,
    bool singleRegion, building::ChunkedBlueprintBuilder& builder) {
    bool hasPos = false, hasSize = false, streamedDirect = false;
    std::array<int32_t, 3> pos{0, 0, 0}, size{0, 0, 0};
    std::vector<PaletteEntryRaw> palette;
    TempLongFile tempStates;

    for (;;) {
        const uint8_t tag = r.readU8(kErr);
        if (tag == 0) break;
        const std::string key = r.readNbtString(kErr);
        if (key == "Position" && tag == 10) {
            pos = readVec3Compound(r);
            hasPos = true;
        } else if (key == "Size" && tag == 10) {
            size = readVec3Compound(r);
            hasSize = true;
        } else if (key == "BlockStatePalette" && tag == 9) {
            palette = readPaletteList(r);
        } else if (key == "BlockStates" && tag == 12) {
            const int32_t count = r.readBEI32(kErr);
            if (count <= 0) throw Error(kErr, "Litematic BlockStates 长度无效");
            const uint64_t words = static_cast<uint64_t>(count);
            if (hasPos && hasSize && !palette.empty()) {
                unpackBlockStatesStream(r, words, pos, size, palette, singleRegion, builder);
                streamedDirect = true;
            } else {
                tempStates.create(spoolBase.string() + ".tmp.litematic");
                tempStates.wordCount = words;
                r.copyToFile(words * 8ULL, tempStates.file, kErr);
            }
        } else {
            r.skipNbtTag(tag, kErr);
        }
    }

    if (!streamedDirect) {
        if (!hasPos || !hasSize || palette.empty() || tempStates.file == nullptr)
            throw Error(kErr, "Litematic 区域缺少必需字段");
        std::fflush(tempStates.file);
        FileByteReader tmpReader(tempStates.path, kErr);
        unpackBlockStatesStream(tmpReader, tempStates.wordCount, pos, size, palette, singleRegion, builder);
    }
}

} // namespace

std::shared_ptr<const building::ChunkedBlueprint> parseLitematicStream(
    ByteReader& rawSource, bool isGzipped, std::string displayName,
    const std::filesystem::path& spoolPath, const building::BlockMapper& mapper) {
    std::unique_ptr<GzipByteReader> gz;
    ByteReader* reader = &rawSource;
    if (isGzipped) {
        gz = std::make_unique<GzipByteReader>(rawSource, kErr);
        reader = gz.get();
    }
    if (reader->readU8(kErr) != 10u) throw Error(kErr, "Litematic NBT 根节点必须为 Compound");
    (void)reader->readNbtString(kErr);

    building::ChunkedBlueprintBuilder builder(spoolPath, "litematic", std::move(displayName), mapper);
    uint32_t regionCountHint = 0;
    bool sawRegions = false;

    for (;;) {
        const uint8_t tag = reader->readU8(kErr);
        if (tag == 0) break;
        const std::string key = reader->readNbtString(kErr);
        if (key == "Metadata" && tag == 10) {
            for (;;) {
                const uint8_t mTag = reader->readU8(kErr);
                if (mTag == 0) break;
                const std::string mKey = reader->readNbtString(kErr);
                if (mKey == "RegionCount" && mTag == 3) {
                    const int32_t rc = reader->readBEI32(kErr);
                    if (rc > 0) regionCountHint = static_cast<uint32_t>(rc);
                } else {
                    reader->skipNbtTag(mTag, kErr);
                }
            }
        } else if (key == "Regions" && tag == 10) {
            sawRegions = true;
            uint32_t seen = 0;
            for (;;) {
                const uint8_t rTag = reader->readU8(kErr);
                if (rTag == 0) break;
                (void)reader->readNbtString(kErr);
                if (rTag != 10u) throw Error(kErr, "Litematic 区域项必须为 Compound");
                ++seen;
                const bool singleRegion = regionCountHint == 1u && seen == 1u;
                parseRegionCompound(*reader, spoolPath, singleRegion, builder);
            }
            if (seen == 0) throw Error(kErr, "Litematic 不包含任何区域");
        } else {
            reader->skipNbtTag(tag, kErr);
        }
    }
    if (!sawRegions) throw Error(kErr, "Litematic 缺少 Regions 节点");
    return builder.finish();
}

}
