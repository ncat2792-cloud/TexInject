#include "StreamingParsers.h"
#include "core/Json.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <vector>

namespace infinite::formats::detail {
namespace {

constexpr const char* kErr = "schematic_file";
constexpr size_t kChunkBuf = 256U * 1024U;
constexpr uint64_t kMemoryStagingThresholdBytes = 64ULL * 1024ULL * 1024ULL;

struct TempFile {
    std::filesystem::path path;
    FILE* file = nullptr;
    std::vector<uint8_t> memory;
    uint64_t size = 0;
    bool present = false;

    void createFile(const std::filesystem::path& p, uint64_t byteLen, ByteReader& r) {
        path = p;
        file = std::fopen(path.c_str(), "w+b");
        if (!file) throw Error(kErr, "无法创建原理图流式临时文件");
        size = byteLen;
        present = true;
        r.copyToFile(size, file, kErr);
    }
    void capture(const std::filesystem::path& p, uint64_t byteLen, ByteReader& r) {
        if (byteLen <= kMemoryStagingThresholdBytes) {
            memory.resize(static_cast<size_t>(byteLen));
            if (byteLen > 0) r.readExact(memory.data(), static_cast<size_t>(byteLen), kErr);
            size = byteLen;
            present = true;
            return;
        }
        createFile(p, byteLen, r);
    }
    void rewind() {
        if (file) {
            std::fflush(file);
            if (fseeko(file, 0, SEEK_SET) != 0) throw Error(kErr, "临时文件定位失败");
        }
    }
    void readAt(uint64_t offset, uint8_t* dst, size_t count, const char* errMsg) const {
        if (file == nullptr) {
            std::copy_n(memory.data() + offset, count, dst);
            return;
        }
        if (fseeko(file, static_cast<off_t>(offset), SEEK_SET) != 0 ||
            std::fread(dst, 1, count, file) != count)
            throw Error(kErr, errMsg);
    }
    void readNext(uint64_t offset, uint8_t* dst, size_t count, const char* errMsg) const {
        if (file == nullptr) {
            std::copy_n(memory.data() + offset, count, dst);
            return;
        }
        if (std::fread(dst, 1, count, file) != count) throw Error(kErr, errMsg);
    }
    ~TempFile() {
        if (file) std::fclose(file);
        if (!path.empty()) {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    }
    TempFile() = default;
    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;
};

int32_t readNbtIntLike(ByteReader& r, uint8_t tag) {
    if (tag == 1) return static_cast<int8_t>(r.readU8(kErr));
    if (tag == 2) return r.readBEI16(kErr);
    if (tag == 3) return r.readBEI32(kErr);
    if (tag == 4) {
        const int64_t v = r.readBEI64(kErr);
        if (v < INT32_MIN || v > INT32_MAX) throw Error(kErr, "原理图整数超出范围");
        return static_cast<int32_t>(v);
    }
    throw Error(kErr, "原理图维度或偏移标签类型无效");
}

void readPaletteCompound(ByteReader& r, std::vector<std::string>& out) {
    for (;;) {
        const uint8_t child = r.readU8(kErr);
        if (child == 0) break;
        const std::string state = r.readNbtString(kErr);
        const int32_t id = readNbtIntLike(r, child);
        if (id < 0 || id > 65535) throw Error(kErr, "原理图调色板索引超出范围");
        const size_t idx = static_cast<size_t>(id);
        if (out.size() <= idx) out.resize(idx + 1);
        out[idx] = state;
    }
    if (out.empty()) throw Error(kErr, "原理图调色板为空");
}

uint64_t validateVolume(const std::array<int32_t, 3>& dims) {
    uint64_t vol = 1;
    for (int32_t d : dims) {
        if (d <= 0 || static_cast<uint64_t>(d) > streamingMaxVoxels / vol)
            throw Error(kErr, "原理图尺寸无效或超过十亿体素上限");
        vol *= static_cast<uint64_t>(d);
    }
    return vol;
}

std::vector<uint32_t> internSpongePalette(const std::vector<std::string>& palette,
    building::ChunkedBlueprintBuilder& builder) {
    std::vector<uint32_t> map(palette.size(), 0u);
    for (size_t i = 0; i < palette.size(); ++i) {
        const std::string& state = palette[i];
        if (state.empty()) continue;
        const size_t bracket = state.find('[');
        const std::string_view name = bracket == std::string::npos
            ? std::string_view(state) : std::string_view(state).substr(0, bracket);
        const std::string_view props = bracket == std::string::npos
            ? std::string_view{} : std::string_view(state).substr(bracket);
        map[i] = builder.internPalette(name, props, 0, false);
    }
    return map;
}

void streamSpongeVarints(ByteReader& source, uint64_t byteLen, const std::array<int32_t, 3>& dims,
    const std::vector<uint32_t>& palMap, building::ChunkedBlueprintBuilder& builder) {
    const uint64_t volume = validateVolume(dims);
    const int32_t width = dims[0], length = dims[2];
    builder.setMonotoneY(true);
    std::vector<uint8_t> buf(kChunkBuf);
    uint64_t remaining = byteLen;
    size_t pos = 0, avail = 0;
    uint64_t index = 0;
    int32_t x = 0, y = 0, z = 0;
    int32_t lastCy = 0;

    auto nextByte = [&]() -> uint8_t {
        if (pos == avail) {
            if (remaining == 0) throw Error(kErr, "Sponge 方块数据提前截断");
            const size_t take = static_cast<size_t>(std::min<uint64_t>(remaining, buf.size()));
            source.readExact(buf.data(), take, kErr);
            remaining -= take;
            pos = 0;
            avail = take;
        }
        return buf[pos++];
    };

    while (index < volume) {
        uint32_t value = 0;
        uint32_t shift = 0;
        for (;;) {
            const uint8_t b = nextByte();
            value |= static_cast<uint32_t>(b & 0x7Fu) << shift;
            if ((b & 0x80u) == 0u) break;
            shift += 7;
            if (shift >= 35) throw Error(kErr, "Sponge 调色板 VarInt 过长");
        }
        if (value >= palMap.size()) throw Error(kErr, "Sponge 调色板索引越界");
        const uint32_t pal = palMap[value];
        if (pal != 0u) builder.setBlock(x, y, z, pal);

        ++index;
        if (++x == width) {
            x = 0;
            if (++z == length) {
                z = 0;
                ++y;
                const int32_t cy = y >> 4;
                if (cy != lastCy) {
                    builder.flushCompletedYSlice(lastCy);
                    lastCy = cy;
                }
            }
        }
    }
    if (remaining != 0 || pos != avail) {
        if (remaining > 0) source.skip(remaining, kErr);
    }
}

void streamMcEditFiles(TempFile& blocksFile, TempFile& dataFile, TempFile& addFile,
    bool schematica, const std::array<int32_t, 3>& dims, building::ChunkedBlueprintBuilder& builder) {
    const uint64_t volume = validateVolume(dims);
    if (blocksFile.size != volume) throw Error(kErr, "MCEdit Blocks 长度与尺寸不匹配");
    const bool hasData = dataFile.present;
    if (hasData && dataFile.size != volume) throw Error(kErr, "MCEdit Data 长度与尺寸不匹配");
    const bool hasAdd = addFile.present;
    if (hasAdd && addFile.size != (volume + 1ULL) / 2ULL) throw Error(kErr, "MCEdit AddBlocks 长度与尺寸不匹配");

    blocksFile.rewind();
    if (hasData) dataFile.rewind();
    if (hasAdd) addFile.rewind();

    builder.setMonotoneY(true);
    std::vector<uint8_t> blkBuf(kChunkBuf);
    std::vector<uint8_t> datBuf(hasData ? kChunkBuf : 0);
    std::vector<uint8_t> addBuf(hasAdd ? (kChunkBuf / 2u + 1u) : 0);
    // 12-bit block id + 4-bit data => 65,536 direct cache entries (zero per-voxel string alloc).
    std::vector<uint32_t> palCache(65536, UINT32_MAX);

    const int32_t width = dims[0], length = dims[2];
    int32_t x = 0, y = 0, z = 0;
    int32_t lastCy = 0;
    uint64_t offset = 0;

    while (offset < volume) {
        const size_t step = static_cast<size_t>(std::min<uint64_t>(volume - offset, kChunkBuf));
        blocksFile.readNext(offset, blkBuf.data(), step, "读取 MCEdit Blocks 缓存失败");
        if (hasData) dataFile.readNext(offset, datBuf.data(), step, "读取 MCEdit Data 缓存失败");
        if (hasAdd) {
            const uint64_t addStart = offset / 2ULL;
            const uint64_t addEnd = (offset + step + 1ULL) / 2ULL;
            const size_t addNeed = static_cast<size_t>(addEnd - addStart);
            addFile.readAt(addStart, addBuf.data(), addNeed, "读取 MCEdit AddBlocks 缓存失败");
        }
        const uint64_t addBase = offset / 2ULL;
        for (size_t i = 0; i < step; ++i) {
            uint16_t id = blkBuf[i];
            if (hasAdd) {
                const uint64_t globalIdx = offset + i;
                const uint8_t byte = addBuf[static_cast<size_t>((globalIdx / 2ULL) - addBase)];
                const unsigned shift = ((globalIdx & 1ULL) == 0ULL) == schematica ? 0u : 4u;
                id |= static_cast<uint16_t>((byte >> shift) & 0x0Fu) << 8;
            }
            if (id != 0u) {
                const uint8_t data = hasData ? static_cast<uint8_t>(datBuf[i] & 0x0Fu) : 0u;
                const uint32_t cacheKey = (static_cast<uint32_t>(id & 0x0FFFu) << 4) | data;
                uint32_t pal = palCache[cacheKey];
                if (pal == UINT32_MAX) {
                    pal = builder.internPalette(std::to_string(id), {}, data, false);
                    palCache[cacheKey] = pal;
                }
                if (pal != 0u) builder.setBlock(x, y, z, pal);
            }
            if (++x == width) {
                x = 0;
                if (++z == length) {
                    z = 0;
                    ++y;
                    const int32_t cy = y >> 4;
                    if (cy != lastCy) {
                        builder.flushCompletedYSlice(lastCy);
                        lastCy = cy;
                    }
                }
            }
        }
        offset += step;
    }
}

struct SchematicParseState {
    std::array<int32_t, 3> dims{0, 0, 0};
    std::vector<std::string> palette;
    bool streamedDirect = false;
    bool schematica = false;
    TempFile spongeBlockData;
    TempFile mcBlocks;
    TempFile mcData;
    TempFile mcAdd;
    std::filesystem::path spoolBase;
    building::ChunkedBlueprintBuilder* builder = nullptr;

    bool dimsReady() const { return dims[0] > 0 && dims[1] > 0 && dims[2] > 0; }

    void readCompoundBody(ByteReader& r) {
        for (;;) {
            const uint8_t tag = r.readU8(kErr);
            if (tag == 0) break;
            const std::string name = r.readNbtString(kErr);
            if (name == "Schematic" && tag == 10) {
                readCompoundBody(r);
            } else if (name == "Width") {
                dims[0] = readNbtIntLike(r, tag);
            } else if (name == "Height") {
                dims[1] = readNbtIntLike(r, tag);
            } else if (name == "Length") {
                dims[2] = readNbtIntLike(r, tag);
            } else if (name == "Palette" && tag == 10) {
                readPaletteCompound(r, palette);
            } else if (name == "Blocks" && tag == 10) {
                readBlocksCompound(r);
            } else if (name == "BlockData" && tag == 7) {
                handleSpongeData(r);
            } else if (name == "Blocks" && tag == 7) {
                const int32_t len = r.readBEI32(kErr);
                if (len < 0) throw Error(kErr, "Blocks 长度无效");
                mcBlocks.capture(spoolBase.string() + ".tmp.blocks", static_cast<uint64_t>(len), r);
            } else if (name == "Data" && tag == 7) {
                const int32_t len = r.readBEI32(kErr);
                if (len < 0) throw Error(kErr, "Data 长度无效");
                mcData.capture(spoolBase.string() + ".tmp.data", static_cast<uint64_t>(len), r);
            } else if (name == "AddBlocks" && tag == 7) {
                const int32_t len = r.readBEI32(kErr);
                if (len < 0) throw Error(kErr, "AddBlocks 长度无效");
                mcAdd.capture(spoolBase.string() + ".tmp.add", static_cast<uint64_t>(len), r);
            } else {
                if (name == "SchematicaMapping") schematica = true;
                r.skipNbtTag(tag, kErr);
            }
        }
    }

    void readBlocksCompound(ByteReader& r) {
        for (;;) {
            const uint8_t tag = r.readU8(kErr);
            if (tag == 0) break;
            const std::string name = r.readNbtString(kErr);
            if (name == "Palette" && tag == 10) readPaletteCompound(r, palette);
            else if (name == "Data" && tag == 7) handleSpongeData(r);
            else r.skipNbtTag(tag, kErr);
        }
    }

    void handleSpongeData(ByteReader& r) {
        const int32_t len = r.readBEI32(kErr);
        if (len < 0) throw Error(kErr, "Sponge BlockData 长度无效");
        const uint64_t byteLen = static_cast<uint64_t>(len);
        if (dimsReady() && !palette.empty()) {
            const std::vector<uint32_t> palMap = internSpongePalette(palette, *builder);
            streamSpongeVarints(r, byteLen, dims, palMap, *builder);
            streamedDirect = true;
        } else {
            spongeBlockData.createFile(spoolBase.string() + ".tmp.voxels", byteLen, r);
        }
    }
};

} // namespace

std::shared_ptr<const building::ChunkedBlueprint> parseSchematicStream(
    ByteReader& rawSource, bool isGzipped, std::string extension, std::string displayName,
    const std::filesystem::path& spoolPath, const building::BlockMapper& mapper) {
    std::unique_ptr<GzipByteReader> gz;
    ByteReader* reader = &rawSource;
    if (isGzipped) {
        gz = std::make_unique<GzipByteReader>(rawSource, kErr);
        reader = gz.get();
    }
    if (reader->readU8(kErr) != 10u) throw Error(kErr, "原理图 NBT 根节点必须为 Compound");
    (void)reader->readNbtString(kErr);

    building::ChunkedBlueprintBuilder builder(spoolPath, std::move(extension), std::move(displayName), mapper);
    SchematicParseState state;
    state.spoolBase = spoolPath;
    state.builder = &builder;
    state.readCompoundBody(*reader);

    if (!state.streamedDirect) {
        if (state.spongeBlockData.file != nullptr) {
            if (!state.dimsReady() || state.palette.empty()) throw Error(kErr, "Sponge 原理图缺少尺寸或调色板");
            state.spongeBlockData.rewind();
            FileByteReader tmpReader(state.spongeBlockData.path, kErr);
            const std::vector<uint32_t> palMap = internSpongePalette(state.palette, builder);
            streamSpongeVarints(tmpReader, state.spongeBlockData.size, state.dims, palMap, builder);
        } else if (state.mcBlocks.present) {
            if (!state.dimsReady()) throw Error(kErr, "MCEdit 原理图缺少尺寸");
            streamMcEditFiles(state.mcBlocks, state.mcData, state.mcAdd, state.schematica, state.dims, builder);
        } else {
            throw Error(kErr, "原理图中未找到方块数据");
        }
    }
    return builder.finish();
}

}
