#include "StreamingWriters.h"
#include "StreamIo.h"
#include "core/Json.h"
#include "platform/crypto/Crypto.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <functional>
#include <unordered_map>
#include <vector>

namespace infinite::formats {
namespace {

constexpr uint64_t kMaxExportVoxels = 1000000000ULL;
constexpr size_t kMaxSlabSubchunks = 2048;

const std::string& infinityKey() {
    static const std::string key = [] {
        constexpr std::array<uint8_t, 32> mask{
            0xd4, 0xf9, 0x67, 0x09, 0xf9, 0x7e, 0xf4, 0x68, 0x0e, 0x57, 0x59, 0xf6, 0xb4, 0x3f, 0x54, 0x2d,
            0x1e, 0x28, 0xaf, 0x8d, 0xd4, 0xde, 0xe4, 0x7e, 0x85, 0x95, 0x84, 0x10, 0x71, 0xf7, 0xe1, 0xe2};
        constexpr std::array<uint8_t, 32> masked{
            0x87, 0x75, 0x3a, 0xde, 0xee, 0xeb, 0x61, 0x71, 0xac, 0x94, 0xc2, 0x0d, 0x5a, 0xab, 0xae, 0x8d,
            0x72, 0x40, 0x63, 0x20, 0xd3, 0x69, 0x3f, 0xca, 0xd7, 0x22, 0x08, 0xa9, 0xf9, 0x86, 0x62, 0xb9};
        std::string value(mask.size(), '\0');
        for (size_t i = 0; i < mask.size(); ++i) value[i] = static_cast<char>(mask[i] ^ masked[i]);
        return value;
    }();
    return key;
}

uint64_t checkedVolume(const std::array<int32_t, 3>& dims, const char* errCode) {
    uint64_t v = 1;
    for (int32_t d : dims) {
        if (d <= 0 || static_cast<uint64_t>(d) > kMaxExportVoxels / v)
            throw Error(errCode, "导出尺寸超出十亿体素上限");
        v *= static_cast<uint64_t>(d);
    }
    return v;
}

std::string fullBlockStateString(const building::ChunkedBlueprint::PaletteEntry& entry) {
    std::string id = entry.bedrockId.empty() ? entry.identifier : entry.bedrockId;
    if (id.find(':') == std::string::npos) id.insert(0, "minecraft:");
    if (!entry.states.empty() && entry.states.front() == '[') return id + entry.states;
    return id;
}

// Visits every voxel in Y -> Z -> X order with strictly bounded memory (<= 32 MiB slab cache).
template <typename Fn>
void streamVoxelsYZX(const building::ChunkedBlueprint& bp, Fn&& emit) {
    const auto lower = bp.minimum();
    const auto upper = bp.maximum();
    const int32_t minCy = building::ChunkedBlueprint::floorDiv16(lower[1]);
    const int32_t maxCy = building::ChunkedBlueprint::floorDiv16(upper[1]);
    const int32_t minCx = building::ChunkedBlueprint::floorDiv16(lower[0]);
    const int32_t maxCx = building::ChunkedBlueprint::floorDiv16(upper[0]);
    const int32_t minCz = building::ChunkedBlueprint::floorDiv16(lower[2]);
    const int32_t maxCz = building::ChunkedBlueprint::floorDiv16(upper[2]);

    using Grid = std::array<uint32_t, building::ChunkedBlueprint::subchunkVolume>;
    std::unordered_map<uint64_t, std::vector<uint32_t>> cyDirs;
    for (uint32_t idx = 0; idx < bp.chunks().size(); ++idx) {
        const auto& c = bp.chunks()[idx].coord;
        cyDirs[static_cast<uint64_t>(static_cast<uint32_t>(c[1]))].push_back(idx);
    }

    std::unordered_map<uint64_t, Grid> cache;
    std::array<uint32_t, 16> zeroRow{};
    for (int32_t cy = minCy; cy <= maxCy; ++cy) {
        cache.clear();
        const auto dit = cyDirs.find(static_cast<uint64_t>(static_cast<uint32_t>(cy)));
        const bool canCacheSlab = dit != cyDirs.end() && dit->second.size() <= kMaxSlabSubchunks;
        if (canCacheSlab) {
            cache.reserve(dit->second.size() * 2 + 1);
            for (uint32_t dirIdx : dit->second) {
                const auto& c = bp.chunks()[dirIdx].coord;
                Grid& g = cache[(static_cast<uint64_t>(static_cast<uint32_t>(c[0])) << 32) |
                                static_cast<uint32_t>(c[2])];
                bp.readSubchunkDense(dirIdx, g);
            }
        }
        const int32_t yStart = std::max(lower[1], cy * 16);
        const int32_t yEnd = std::min(upper[1], cy * 16 + 15);
        for (int32_t y = yStart; y <= yEnd; ++y) {
            const int32_t ly = y - cy * 16;
            for (int32_t cz = minCz; cz <= maxCz; ++cz) {
                if (!canCacheSlab) {
                    cache.clear();
                    for (int32_t cx = minCx; cx <= maxCx; ++cx) {
                        const auto dir = bp.findChunk(cx, cy, cz);
                        if (!dir) continue;
                        Grid& g = cache[(static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) |
                                        static_cast<uint32_t>(cz)];
                        bp.readSubchunkDense(*dir, g);
                    }
                }
                const int32_t zStart = std::max(lower[2], cz * 16);
                const int32_t zEnd = std::min(upper[2], cz * 16 + 15);
                for (int32_t z = zStart; z <= zEnd; ++z) {
                    const int32_t lz = z - cz * 16;
                    const size_t rowOff = static_cast<size_t>((ly << 8) | (lz << 4));
                    for (int32_t cx = minCx; cx <= maxCx; ++cx) {
                        const int32_t xStart = std::max(lower[0], cx * 16);
                        const int32_t xEnd = std::min(upper[0], cx * 16 + 15);
                        const int32_t lx0 = xStart - cx * 16;
                        const size_t span = static_cast<size_t>(xEnd - xStart + 1);
                        const auto git = cache.find(
                            (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) |
                            static_cast<uint32_t>(cz));
                        const uint32_t* ptr = git != cache.end()
                            ? (git->second.data() + rowOff + lx0) : zeroRow.data();
                        emit(ptr, span);
                    }
                }
            }
        }
    }
}

size_t varintLength(uint32_t v) {
    size_t n = 1;
    while (v >= 0x80u) { v >>= 7; ++n; }
    return n;
}

void writeSpongeV2(const building::ChunkedBlueprint& bp, ByteWriter& out) {
    constexpr const char* kErr = "schematic_file";
    const auto dims = bp.dimensions();
    if (dims[0] > INT16_MAX || dims[1] > INT16_MAX || dims[2] > INT16_MAX)
        throw Error(kErr, "Sponge 原理图单轴尺寸不能超过 32767");
    const uint64_t volume = checkedVolume(dims, kErr);

    const auto& pal = bp.palette();
    std::unordered_map<std::string, uint32_t> dedup;
    dedup.emplace("minecraft:air", 0u);
    std::vector<std::string> uniquePalette{"minecraft:air"};
    std::vector<uint32_t> remap(pal.size() + 1, 0u);
    uint64_t blockDataBytes = volume - bp.count(); // air = palette 0 (1 byte each)
    for (size_t i = 0; i < pal.size(); ++i) {
        const std::string key = fullBlockStateString(pal[i]);
        auto [it, ins] = dedup.emplace(key, static_cast<uint32_t>(uniquePalette.size()));
        if (ins) uniquePalette.push_back(key);
        remap[i + 1] = it->second;
        blockDataBytes += pal[i].count * varintLength(it->second);
    }
    if (blockDataBytes > static_cast<uint64_t>(INT32_MAX))
        throw Error(kErr, "Sponge BlockData 超过 NBT ByteArray 2 GiB 上限");

    GzipByteWriter gz(out, kErr, 1);
    gz.writeU8(10); gz.writeNbtString("Schematic");
    gz.writeU8(3); gz.writeNbtString("Version"); gz.writeBE32(2);
    gz.writeU8(3); gz.writeNbtString("DataVersion"); gz.writeBE32(3953);
    gz.writeU8(2); gz.writeNbtString("Width"); gz.writeBE16(static_cast<uint16_t>(dims[0]));
    gz.writeU8(2); gz.writeNbtString("Height"); gz.writeBE16(static_cast<uint16_t>(dims[1]));
    gz.writeU8(2); gz.writeNbtString("Length"); gz.writeBE16(static_cast<uint16_t>(dims[2]));
    gz.writeU8(11); gz.writeNbtString("Offset"); gz.writeBE32(3);
    gz.writeBE32(0); gz.writeBE32(0); gz.writeBE32(0);
    gz.writeU8(3); gz.writeNbtString("PaletteMax"); gz.writeBE32(static_cast<uint32_t>(uniquePalette.size()));

    gz.writeU8(10); gz.writeNbtString("Palette");
    for (uint32_t idx = 0; idx < uniquePalette.size(); ++idx) {
        gz.writeU8(3); gz.writeNbtString(uniquePalette[idx]); gz.writeBE32(idx);
    }
    gz.writeU8(0); // end Palette

    gz.writeU8(7); gz.writeNbtString("BlockData");
    gz.writeBE32(static_cast<uint32_t>(blockDataBytes));
    std::vector<uint8_t> chunkBuf;
    chunkBuf.reserve(65536);
    streamVoxelsYZX(bp, [&](const uint32_t* row, size_t count) {
        for (size_t i = 0; i < count; ++i) {
            uint32_t v = remap[row[i]];
            do {
                uint8_t b = static_cast<uint8_t>(v & 0x7Fu);
                v >>= 7;
                if (v != 0) b |= 0x80u;
                chunkBuf.push_back(b);
            } while (v != 0);
        }
        if (chunkBuf.size() >= 60000u) {
            gz.write(chunkBuf.data(), chunkBuf.size());
            chunkBuf.clear();
        }
    });
    if (!chunkBuf.empty()) gz.write(chunkBuf.data(), chunkBuf.size());
    gz.writeU8(0); // end Schematic
    gz.finish();
}

void writeLitematicV6(const building::ChunkedBlueprint& bp, ByteWriter& out) {
    constexpr const char* kErr = "litematic_file";
    const auto dims = bp.dimensions();
    const uint64_t volume = checkedVolume(dims, kErr);
    const auto& pal = bp.palette();
    const size_t palSize = pal.size() + 1;
    if (palSize > 65536u) throw Error(kErr, "Litematic 调色板超过 65536 上限");
    const uint32_t bits = palSize <= 1u ? 2u : std::max(2u, static_cast<uint32_t>(std::bit_width(palSize - 1u)));
    const uint64_t fullWords = (volume / 64ULL) * bits;
    const uint64_t tailBits = (volume % 64ULL) * bits;
    const uint64_t wordCount = fullWords + (tailBits + 63ULL) / 64ULL;
    if (wordCount > static_cast<uint64_t>(INT32_MAX))
        throw Error(kErr, "Litematic BlockStates 超过 NBT LongArray 上限");

    GzipByteWriter gz(out, kErr, 1);
    auto writeVec3 = [&](std::string_view tag, const std::array<int32_t, 3>& v) {
        gz.writeU8(10); gz.writeNbtString(tag);
        gz.writeU8(3); gz.writeNbtString("x"); gz.writeBE32(static_cast<uint32_t>(v[0]));
        gz.writeU8(3); gz.writeNbtString("y"); gz.writeBE32(static_cast<uint32_t>(v[1]));
        gz.writeU8(3); gz.writeNbtString("z"); gz.writeBE32(static_cast<uint32_t>(v[2]));
        gz.writeU8(0);
    };

    gz.writeU8(10); gz.writeNbtString("");
    gz.writeU8(3); gz.writeNbtString("Version"); gz.writeBE32(6);
    gz.writeU8(3); gz.writeNbtString("SubVersion"); gz.writeBE32(1);
    gz.writeU8(3); gz.writeNbtString("MinecraftDataVersion"); gz.writeBE32(3953);

    gz.writeU8(10); gz.writeNbtString("Metadata");
    gz.writeU8(8); gz.writeNbtString("Name"); gz.writeNbtString(bp.name().empty() ? "Export" : bp.name());
    writeVec3("EnclosingSize", dims);
    gz.writeU8(3); gz.writeNbtString("RegionCount"); gz.writeBE32(1);
    gz.writeU8(4); gz.writeNbtString("TotalBlocks"); gz.writeBE64(bp.count());
    gz.writeU8(4); gz.writeNbtString("TotalVolume"); gz.writeBE64(volume);
    gz.writeU8(0); // end Metadata

    gz.writeU8(10); gz.writeNbtString("Regions");
    gz.writeU8(10); gz.writeNbtString("Main");
    writeVec3("Position", {0, 0, 0});
    writeVec3("Size", dims);

    gz.writeU8(9); gz.writeNbtString("BlockStatePalette");
    gz.writeU8(10); gz.writeBE32(static_cast<uint32_t>(palSize));
    // Palette 0 = minecraft:air
    gz.writeU8(8); gz.writeNbtString("Name"); gz.writeNbtString("minecraft:air"); gz.writeU8(0);
    for (const auto& entry : pal) {
        std::string id = entry.bedrockId.empty() ? entry.identifier : entry.bedrockId;
        if (id.find(':') == std::string::npos) id.insert(0, "minecraft:");
        gz.writeU8(8); gz.writeNbtString("Name"); gz.writeNbtString(id);
        if (entry.states.size() >= 3 && entry.states.front() == '[' && entry.states.back() == ']') {
            gz.writeU8(10); gz.writeNbtString("Properties");
            const std::string_view inner(entry.states.data() + 1, entry.states.size() - 2);
            size_t p = 0;
            while (p < inner.size()) {
                const size_t comma = inner.find(',', p);
                const std::string_view kv = comma == std::string_view::npos
                    ? inner.substr(p) : inner.substr(p, comma - p);
                const size_t eq = kv.find('=');
                if (eq != std::string_view::npos && eq > 0) {
                    gz.writeU8(8); gz.writeNbtString(kv.substr(0, eq)); gz.writeNbtString(kv.substr(eq + 1));
                }
                if (comma == std::string_view::npos) break;
                p = comma + 1;
            }
            gz.writeU8(0);
        }
        gz.writeU8(0);
    }

    gz.writeU8(12); gz.writeNbtString("BlockStates");
    gz.writeBE32(static_cast<uint32_t>(wordCount));
    std::vector<uint8_t> wordBuf;
    wordBuf.reserve(65536);
    uint64_t currentWord = 0;
    uint32_t usedBits = 0;
    auto pushWord = [&](uint64_t w) {
        for (int shift = 56; shift >= 0; shift -= 8) wordBuf.push_back(static_cast<uint8_t>(w >> shift));
        if (wordBuf.size() >= 60000u) {
            gz.write(wordBuf.data(), wordBuf.size());
            wordBuf.clear();
        }
    };
    streamVoxelsYZX(bp, [&](const uint32_t* row, size_t count) {
        for (size_t i = 0; i < count; ++i) {
            const uint64_t val = row[i];
            currentWord |= val << usedBits;
            if (usedBits + bits >= 64u) {
                pushWord(currentWord);
                const uint32_t spill = usedBits + bits - 64u;
                currentWord = spill > 0 ? (val >> (bits - spill)) : 0ULL;
                usedBits = spill;
            } else {
                usedBits += bits;
            }
        }
    });
    if (usedBits > 0) pushWord(currentWord);
    if (!wordBuf.empty()) gz.write(wordBuf.data(), wordBuf.size());

    gz.writeU8(0); // end Main
    gz.writeU8(0); // end Regions
    gz.writeU8(0); // end Root
    gz.finish();
}

void writeIBuildBody(const building::ChunkedBlueprint& bp, ByteWriter& out) {
    constexpr const char* kErr = "ibuild_file";
    const auto dims = bp.dimensions();
    const uint64_t volume = checkedVolume(dims, kErr);
    const auto& pal = bp.palette();
    if (pal.size() + 1 > 65536u) throw Error(kErr, "IBuild 调色板超过 65536 上限");
    const std::string& name = bp.name();
    const auto& cmds = bp.commandBlocks();
    const uint32_t flags = cmds.empty() ? 0u : 2u;

    uint8_t header[96]{};
    std::memcpy(header, "ICBUILD\x01", 8);
    auto put32 = [&](size_t off, uint32_t v) {
        header[off] = static_cast<uint8_t>(v); header[off + 1] = static_cast<uint8_t>(v >> 8);
        header[off + 2] = static_cast<uint8_t>(v >> 16); header[off + 3] = static_cast<uint8_t>(v >> 24);
    };
    auto put64 = [&](size_t off, uint64_t v) {
        for (size_t i = 0; i < 8; ++i) header[off + i] = static_cast<uint8_t>(v >> (i * 8));
    };
    put32(8, 1); put32(12, flags);
    put32(16, static_cast<uint32_t>(dims[0])); put32(20, static_cast<uint32_t>(dims[1])); put32(24, static_cast<uint32_t>(dims[2]));
    put32(28, static_cast<uint32_t>(bp.sourceOrigin()[0]));
    put32(32, static_cast<uint32_t>(bp.sourceOrigin()[1]));
    put32(36, static_cast<uint32_t>(bp.sourceOrigin()[2]));
    put64(40, volume);
    put32(48, static_cast<uint32_t>(pal.size() + 1));
    put64(52, volume);
    put64(60, 0);
    put64(68, cmds.size());
    put32(76, static_cast<uint32_t>(name.size()));
    put32(80, 96);
    put32(84, 24);
    out.write(header, sizeof(header));

    Crc32ByteWriter crc(out);
    auto putStr = [&](std::string_view s) {
        crc.writeLE32(static_cast<uint32_t>(s.size()));
        if (!s.empty()) crc.write(reinterpret_cast<const uint8_t*>(s.data()), s.size());
    };
    putStr(name);
    putStr("minecraft:air");
    for (const auto& entry : pal) putStr(fullBlockStateString(entry));

    for (const auto& cmd : cmds) {
        for (int32_t c : cmd.position) crc.writeLE32(static_cast<uint32_t>(c));
        crc.writeLE16(cmd.mode);
        crc.writeU8(cmd.flags);
        crc.writeU8(0);
        crc.writeLE32(static_cast<uint32_t>(cmd.tickDelay));
        putStr(cmd.command);
        putStr(cmd.lastOutput);
        putStr(cmd.name);
        putStr(cmd.filteredName);
    }

    std::vector<uint8_t> idxBuf;
    idxBuf.reserve(65536);
    streamVoxelsYZX(bp, [&](const uint32_t* row, size_t count) {
        for (size_t i = 0; i < count; ++i) {
            const uint16_t v = static_cast<uint16_t>(row[i]);
            idxBuf.push_back(static_cast<uint8_t>(v));
            idxBuf.push_back(static_cast<uint8_t>(v >> 8));
        }
        if (idxBuf.size() >= 60000u) {
            crc.write(idxBuf.data(), idxBuf.size());
            idxBuf.clear();
        }
    });
    if (!idxBuf.empty()) crc.write(idxBuf.data(), idxBuf.size());

    const uint64_t payloadLen = crc.bytesWritten();
    const uint32_t checksum = crc.checksum();
    out.write(reinterpret_cast<const uint8_t*>("ICBEND\x01\x00"), 8);
    out.writeLE64(payloadLen);
    out.writeLE32(checksum);
    out.writeLE32(0);
}

void writeInfinityFile(const building::ChunkedBlueprint& bp, const std::filesystem::path& outputPath) {
    constexpr const char* kErr = "infinity_file";
    const std::filesystem::path compTmp = outputPath.string() + ".tmp.comp";
    struct Cleaner {
        std::filesystem::path p;
        ~Cleaner() { std::error_code ec; std::filesystem::remove(p, ec); }
    } clean{compTmp};

    uint64_t rawIBuildBytes = 0;
    {
        FileByteWriter compFile(compTmp, kErr);
        uint8_t compHeader[32]{};
        compFile.write(compHeader, sizeof(compHeader)); // placeholder
        BrotliByteWriter brotli(compFile, kErr, 2);
        struct CountingWriter final : ByteWriter {
            ByteWriter& dst;
            uint64_t total = 0;
            explicit CountingWriter(ByteWriter& d) : dst(d) {}
            void write(const uint8_t* s, size_t n) override { dst.write(s, n); total += n; }
        } counter(brotli);
        writeIBuildBody(bp, counter);
        rawIBuildBytes = counter.total;
        brotli.finish();
        compFile.finish();
    }

    // Patch INFCOMP header in compTmp.
    {
        FILE* patch = std::fopen(compTmp.c_str(), "r+b");
        if (!patch) throw Error(kErr, "无法回写 Infinity 压缩头");
        uint8_t compHeader[32]{};
        std::memcpy(compHeader, "INFCOMP\0", 8);
        compHeader[8] = 1; compHeader[12] = 32; compHeader[16] = 1;
        for (size_t i = 0; i < 8; ++i) compHeader[24 + i] = static_cast<uint8_t>(rawIBuildBytes >> (i * 8));
        if (std::fwrite(compHeader, 1, sizeof(compHeader), patch) != sizeof(compHeader) || std::fclose(patch) != 0)
            throw Error(kErr, "回写 Infinity 压缩头失败");
    }

    FileByteReader compIn(compTmp, kErr);
    const uint64_t compSize = compIn.size();
    const std::string nonce = crypto::random(12);
    uint8_t cryptoHeader[64]{};
    std::memcpy(cryptoHeader, "INFCRYPT", 8);
    cryptoHeader[8] = 1; cryptoHeader[12] = 64; cryptoHeader[16] = 1;
    for (size_t i = 0; i < 8; ++i) cryptoHeader[24 + i] = static_cast<uint8_t>(compSize >> (i * 8));
    std::memcpy(cryptoHeader + 32, nonce.data(), 12);

    FileByteWriter outFile(outputPath, kErr);
    outFile.write(cryptoHeader, sizeof(cryptoHeader));
    GcmByteWriter gcm(outFile, infinityKey(), nonce,
        std::string_view(reinterpret_cast<const char*>(cryptoHeader), sizeof(cryptoHeader)), kErr);
    std::vector<uint8_t> buf(256U * 1024U);
    uint64_t left = compSize;
    while (left > 0) {
        const size_t take = static_cast<size_t>(std::min<uint64_t>(left, buf.size()));
        compIn.readExact(buf.data(), take, kErr);
        gcm.write(buf.data(), take);
        left -= take;
    }
    gcm.finish();
    outFile.finish();
}

void writeBdxFile(const building::ChunkedBlueprint& bp, ByteWriter& out) {
    constexpr const char* kErr = "bdx_file";
    out.write(reinterpret_cast<const uint8_t*>("BD@"), 3);
    BrotliByteWriter brotli(out, kErr, 2);
    brotli.write(reinterpret_cast<const uint8_t*>("BDX\0"), 4);
    brotli.writeCString(bp.name().empty() ? "InfiniteTexture" : bp.name());

    const auto& pal = bp.palette();
    std::unordered_map<std::string, uint16_t> pool;
    std::vector<uint16_t> nameIds(pal.size(), 0u);
    auto internPool = [&](const std::string& s) -> uint16_t {
        auto [it, ins] = pool.emplace(s, static_cast<uint16_t>(pool.size()));
        if (ins) {
            if (pool.size() > 65536u) throw Error(kErr, "BDX 字符串池超过 65536 上限");
            brotli.writeU8(1);
            brotli.writeCString(s);
        }
        return it->second;
    };
    for (size_t i = 0; i < pal.size(); ++i) {
        std::string id = pal[i].bedrockId.empty() ? pal[i].identifier : pal[i].bedrockId;
        if (id.find(':') == std::string::npos) id.insert(0, "minecraft:");
        nameIds[i] = internPool(id);
    }

    std::vector<uint32_t> order(bp.chunks().size());
    for (uint32_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        const auto& ca = bp.chunks()[a].coord;
        const auto& cb = bp.chunks()[b].coord;
        if (ca[1] != cb[1]) return ca[1] < cb[1];
        if (ca[2] != cb[2]) return ca[2] < cb[2];
        return ca[0] < cb[0];
    });

    const auto origin = bp.minimum();
    std::array<int32_t, 3> cursor{0, 0, 0};
    std::vector<building::ChunkedBlueprint::SubchunkEntry> entries;
    auto emitDelta = [&](size_t axis, int32_t delta) {
        if (delta == 0) return;
        if (delta == 1) { brotli.writeU8(static_cast<uint8_t>(14 + axis * 2)); return; }
        if (delta == -1) { brotli.writeU8(static_cast<uint8_t>(15 + axis * 2)); return; }
        if (delta >= -128 && delta <= 127) {
            brotli.writeU8(static_cast<uint8_t>(28 + axis));
            brotli.writeU8(static_cast<uint8_t>(static_cast<int8_t>(delta)));
            return;
        }
        if (delta >= -32768 && delta <= 32767) {
            brotli.writeU8(static_cast<uint8_t>(20 + axis * 2));
            brotli.writeBE16(static_cast<uint16_t>(static_cast<int16_t>(delta)));
            return;
        }
        brotli.writeU8(static_cast<uint8_t>(21 + axis * 2));
        brotli.writeBE32(static_cast<uint32_t>(delta));
    };

    for (uint32_t dirIdx : order) {
        const auto& meta = bp.chunks()[dirIdx];
        bp.readSubchunkSparse(dirIdx, entries);
        const int32_t bx = meta.coord[0] * 16 - origin[0];
        const int32_t by = meta.coord[1] * 16 - origin[1];
        const int32_t bz = meta.coord[2] * 16 - origin[2];
        for (const auto& e : entries) {
            const auto lc = building::ChunkedBlueprint::localToCoords(e.localIdx);
            const std::array<int32_t, 3> target{bx + lc[0], by + lc[1], bz + lc[2]};
            for (size_t axis = 0; axis < 3; ++axis) emitDelta(axis, target[axis] - cursor[axis]);
            cursor = target;
            const auto& pe = pal[e.paletteId - 1u];
            brotli.writeU8(7);
            brotli.writeBE16(nameIds[e.paletteId - 1u]);
            brotli.writeBE16(pe.bedrockAux);
        }
    }
    brotli.writeU8(88);
    brotli.finish();
}

} // namespace

uint64_t streamWriteBlueprintFile(const building::ChunkedBlueprint& blueprint,
    std::string_view format, const std::filesystem::path& outputPath) {
    if (outputPath.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(outputPath.parent_path(), ec);
    }
    if (format == "infinity") {
        writeInfinityFile(blueprint, outputPath);
        std::error_code ec;
        return std::filesystem::file_size(outputPath, ec);
    }
    FileByteWriter out(outputPath, "building_export");
    if (format == "ibuild") writeIBuildBody(blueprint, out);
    else if (format == "schematic" || format == "schem") writeSpongeV2(blueprint, out);
    else if (format == "litematic") writeLitematicV6(blueprint, out);
    else if (format == "bdx") writeBdxFile(blueprint, out);
    else throw Error("building_format", "不支持导出该建筑格式");
    out.finish();
    return out.bytesWritten();
}

}
