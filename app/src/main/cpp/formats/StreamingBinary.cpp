#include "StreamingParsers.h"
#include "Infinity.h"
#include "core/Json.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace infinite::formats {
namespace {

constexpr size_t kIBuildHeaderBytes = 96;
constexpr size_t kIBuildTrailerBytes = 24;
constexpr size_t kInfinityCryptoHeader = 64;
constexpr size_t kInfinityCompHeader = 32;
constexpr size_t kInfinityNonceOffset = 32;
constexpr size_t kInfinityNonceSize = 12;
constexpr size_t kInfinityTagSize = 16;

uint32_t readU32Le(const uint8_t* p) {
    return uint32_t{p[0]} | (uint32_t{p[1]} << 8) | (uint32_t{p[2]} << 16) | (uint32_t{p[3]} << 24);
}

uint64_t readU64Le(const uint8_t* p) {
    uint64_t out = 0;
    for (int i = 7; i >= 0; --i) out = (out << 8) | p[i];
    return out;
}

std::string readLenString(ByteReader& r, size_t maxLen, const char* errCode) {
    const uint32_t len = r.readLE32(errCode);
    if (len > maxLen) throw Error(errCode, "建筑字符串长度超限");
    std::string s(len, '\0');
    if (len > 0) r.readExact(reinterpret_cast<uint8_t*>(s.data()), len, errCode);
    return s;
}

// --- BDX Streaming Reader ---
class BdxBuffered {
public:
    explicit BdxBuffered(ByteReader& src) : source(src), buf(65536) {}

    uint8_t byte() {
        ensure(1);
        return buf[pos++];
    }
    uint8_t peek(size_t offset) {
        ensure(offset + 1);
        return buf[pos + offset];
    }
    uint16_t word() {
        ensure(2);
        const uint16_t v = static_cast<uint16_t>((uint16_t{buf[pos]} << 8) | buf[pos + 1]);
        pos += 2;
        return v;
    }
    uint32_t u32be() {
        ensure(4);
        const uint32_t v = (uint32_t{buf[pos]} << 24) | (uint32_t{buf[pos + 1]} << 16) |
                           (uint32_t{buf[pos + 2]} << 8) | buf[pos + 3];
        pos += 4;
        return v;
    }
    uint16_t u16le() {
        ensure(2);
        const uint16_t v = static_cast<uint16_t>(buf[pos] | (uint16_t{buf[pos + 1]} << 8));
        pos += 2;
        return v;
    }
    uint32_t u32le() {
        ensure(4);
        const uint32_t v = readU32Le(buf.data() + pos);
        pos += 4;
        return v;
    }
    int32_t signedBE(size_t width) {
        if (width == 1) return static_cast<int8_t>(byte());
        if (width == 2) return static_cast<int16_t>(word());
        return static_cast<int32_t>(u32be());
    }
    void skip(size_t n) {
        while (n > 0) {
            if (pos < end) {
                const size_t take = std::min(n, end - pos);
                pos += take;
                n -= take;
            } else {
                ensure(1);
            }
        }
    }
    std::string cstring(size_t maxLen) {
        std::string out;
        for (;;) {
            const uint8_t b = byte();
            if (b == 0) return out;
            if (out.size() >= maxLen) throw Error("bdx_file", "BDX 字符串超长");
            out.push_back(static_cast<char>(b));
        }
    }
    std::string readLeString(size_t maxLen) {
        const uint16_t len = u16le();
        if (len > maxLen) throw Error("bdx_file", "BDX NBT 字符串超长");
        std::string s(len, '\0');
        for (uint16_t i = 0; i < len; ++i) s[i] = static_cast<char>(byte());
        return s;
    }
    void skipLeNbt(uint8_t tag, int depth = 0) {
        if (depth > 64) throw Error("bdx_file", "BDX NBT 嵌套过深");
        static constexpr uint8_t widths[6]{1, 2, 4, 8, 4, 8};
        if (tag >= 1 && tag <= 6) { skip(widths[tag - 1]); return; }
        if (tag == 8) { skip(u16le()); return; }
        if (tag == 7 || tag == 11 || tag == 12) {
            const size_t w = tag == 11 ? 4u : (tag == 12 ? 8u : 1u);
            skip(static_cast<size_t>(u32le()) * w);
            return;
        }
        if (tag == 9) {
            const uint8_t child = byte();
            const uint32_t count = u32le();
            for (uint32_t i = 0; i < count; ++i) skipLeNbt(child, depth + 1);
            return;
        }
        if (tag == 10) {
            for (;;) {
                const uint8_t child = byte();
                if (child == 0) return;
                skip(u16le());
                skipLeNbt(child, depth + 1);
            }
        }
        throw Error("bdx_file", "BDX NBT 类型无效");
    }
    void skipEntityNbt() {
        if (byte() != 10u) throw Error("bdx_file", "BDX 方块实体 NBT 根节点无效");
        skip(u16le());
        skipLeNbt(10, 0);
    }

private:
    void ensure(size_t need) {
        if (end - pos >= need) return;
        const size_t rem = end - pos;
        if (rem > 0 && pos > 0) std::memmove(buf.data(), buf.data() + pos, rem);
        pos = 0;
        end = rem;
        while (end < need) {
            if (buf.size() < need) buf.resize(std::max(buf.size() * 2, need));
            const size_t got = source.readSome(buf.data() + end, buf.size() - end);
            if (got == 0) throw Error("bdx_file", "BDX 流提前截断");
            end += got;
        }
    }
    ByteReader& source;
    std::vector<uint8_t> buf;
    size_t pos = 0, end = 0;
};

bool isBdxOp(uint8_t v) { return (v >= 1 && v <= 9) || (v >= 12 && v <= 41) || v == 88; }
bool isBdxStep(uint8_t v) { return v >= 14 && v <= 19; }

std::string normalizeBdxId(std::string_view raw) {
    std::string out(raw);
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (!out.empty() && out.find(':') == std::string::npos) out.insert(0, "minecraft:");
    return out;
}

bool isBdxCommandBlock(std::string_view name) {
    return name == "minecraft:command_block" || name == "minecraft:repeating_command_block" ||
        name == "minecraft:chain_command_block" || name == "minecraft:impulse_command_block";
}

uint16_t bdxCommandModeForName(std::string_view name) {
    if (name == "minecraft:repeating_command_block") return 1;
    if (name == "minecraft:chain_command_block") return 2;
    return 0;
}

uint16_t readBdxCommand(BdxBuffered& in, int& flagLayout, std::array<int32_t, 3> pos,
    building::ChunkedBlueprintBuilder& builder) {
    const uint32_t mode = in.u32be();
    if (mode > 2) throw Error("bdx_file", "BDX 命令方块模式无效");
    const std::string text = in.cstring(1024U * 1024U);
    const std::string name = in.cstring(1024U * 1024U);
    const std::string lastOut = in.cstring(1024U * 1024U);
    const int32_t delay = in.signedBE(4);
    const bool execFirst = in.byte() != 0;
    const bool trackOut = in.byte() != 0;
    const bool conditional = in.byte() != 0;
    if (flagLayout == 0) {
        const uint8_t next = in.peek(0);
        if (next == 0 || (next == 1 && in.peek(1) != 0 && isBdxOp(in.peek(1)))) flagLayout = 1;
        else if (isBdxStep(next) && in.peek(1) == next) flagLayout = 3;
        else if (isBdxOp(next)) flagLayout = 2;
        else flagLayout = 3;
    }
    bool needRedstone = mode == 0;
    if (flagLayout == 1) needRedstone = in.byte() != 0;
    else if (flagLayout == 3) {
        const uint8_t p0 = in.peek(0);
        if (!isBdxOp(p0) || (isBdxStep(p0) && in.peek(1) == p0)) (void)in.byte();
    }
    const uint8_t flags = static_cast<uint8_t>((execFirst ? 1u : 0u) | (trackOut ? 2u : 0u) |
        (conditional ? 4u : 0u) | (needRedstone ? 8u : 0u));
    builder.addCommandBlock({pos, static_cast<uint16_t>(mode), flags, delay, text, lastOut, name, {}});
    return static_cast<uint16_t>(mode);
}

void readBdxCommandNbt(BdxBuffered& in, std::array<int32_t, 3> pos, uint16_t mode,
    building::ChunkedBlueprintBuilder& builder) {
    if (in.byte() != 10u) throw Error("bdx_file", "BDX 方块实体 NBT 根节点无效");
    in.skip(in.u16le());
    IBuild::CommandBlock cmd{pos, mode, 0, 0, {}, {}, {}, {}};
    bool execFirst = false, trackOut = true, conditional = false;
    bool needRedstone = (mode == 0);
    for (;;) {
        const uint8_t tag = in.byte();
        if (tag == 0) break;
        const std::string key = in.readLeString(1024);
        if (tag == 8 && key == "Command") cmd.command = in.readLeString(1024U * 1024U);
        else if (tag == 8 && key == "CustomName") cmd.name = in.readLeString(65536);
        else if (tag == 8 && key == "LastOutput") cmd.lastOutput = in.readLeString(65536);
        else if (tag == 3 && key == "TickDelay") cmd.tickDelay = static_cast<int32_t>(in.u32le());
        else if (tag == 1 && key == "ExecuteOnFirstTick") execFirst = in.byte() != 0;
        else if (tag == 1 && key == "TrackOutput") trackOut = in.byte() != 0;
        else if (tag == 1 && key == "conditionalMode") conditional = in.byte() != 0;
        else if (tag == 1 && key == "auto") needRedstone = in.byte() == 0;
        else in.skipLeNbt(tag, 1);
    }
    cmd.flags = static_cast<uint8_t>((execFirst ? 1u : 0u) | (trackOut ? 2u : 0u) |
        (conditional ? 4u : 0u) | (needRedstone ? 8u : 0u));
    builder.addCommandBlock(std::move(cmd));
}

void skipBdxItems(BdxBuffered& in) {
    const uint8_t count = in.byte();
    for (uint8_t i = 0; i < count; ++i) {
        (void)in.cstring(16384);
        (void)in.byte();
        (void)in.word();
        (void)in.byte();
    }
}

} // namespace

namespace detail {

std::shared_ptr<const building::ChunkedBlueprint> parseBdxStream(
    ByteReader& rawSource, std::string displayName, const std::filesystem::path& spoolPath,
    const building::BlockMapper& mapper, const Bdx::RuntimeLookup& runtime) {
    uint8_t magic[3];
    rawSource.readExact(magic, 3, "bdx_file");
    if (magic[0] != 'B' || magic[1] != 'D' || magic[2] != '@')
        throw Error("bdx_file", "BDX 文件头缺少 BD@ 魔数");
    BrotliByteReader brotli(rawSource, "bdx_file");
    BdxBuffered in(brotli);
    if (in.byte() != 'B' || in.byte() != 'D' || in.byte() != 'X' || in.byte() != 0)
        throw Error("bdx_file", "BDX 解压流头无效");
    const std::string author = in.cstring(1024U * 1024U);
    building::ChunkedBlueprintBuilder builder(spoolPath, "bdx",
        displayName.empty() ? author : std::move(displayName), mapper);

    std::vector<std::string> strings;
    std::array<int32_t, 3> pos{0, 0, 0};
    int flagLayout = 0;
    std::optional<uint8_t> pool;
    std::unordered_map<uint64_t, uint32_t> runtimePalCache;

    auto moveAxis = [&](size_t axis, int64_t delta, bool reset) {
        const int64_t next = int64_t{pos[axis]} + delta;
        if (next < INT32_MIN || next > INT32_MAX) throw Error("bdx_file", "BDX 坐标溢出");
        if (reset) pos = {0, 0, 0};
        pos[axis] = static_cast<int32_t>(next);
    };
    auto poolStr = [&]() -> const std::string& {
        const uint16_t idx = in.word();
        if (idx >= strings.size()) throw Error("bdx_file", "BDX 字符串池索引越界");
        return strings[idx];
    };
    auto placeRuntime = [&](size_t width) {
        if (!pool || !runtime) throw Error("bdx_file", "BDX 运行时方块解析器不可用");
        const uint32_t id = width == 2 ? uint32_t{in.word()} : in.u32be();
        const uint64_t key = (uint64_t{*pool} << 32) | id;
        auto it = runtimePalCache.find(key);
        uint32_t pal = 0;
        if (it != runtimePalCache.end()) {
            pal = it->second;
        } else {
            const Bdx::RuntimeBlock rb = runtime(*pool, id);
            pal = builder.internPalette(normalizeBdxId(rb.identifier), {}, rb.aux, true);
            runtimePalCache.emplace(key, pal);
        }
        builder.setBlock(pos[0], pos[1], pos[2], pal);
    };

    for (;;) {
        const uint8_t op = in.byte();
        if (op == 88) break;
        if (op >= 14 && op <= 19) {
            moveAxis((op - 14) / 2, (op & 1) ? -1 : 1, false);
        } else if (op >= 20 && op <= 25) {
            moveAxis((op - 20) / 2, in.signedBE((op & 1) ? 4 : 2), false);
        } else if (op >= 28 && op <= 30) {
            moveAxis(op - 28, in.signedBE(1), false);
        } else if (op == 1) {
            strings.push_back(in.cstring(16384));
        } else if (op == 2) { moveAxis(0, in.word(), true);
        } else if (op == 3) { moveAxis(0, 1, true);
        } else if (op == 4) { moveAxis(1, in.word(), true);
        } else if (op == 6) { moveAxis(2, in.word(), true);
        } else if (op == 8) { moveAxis(2, 1, true);
        } else if (op == 12) { moveAxis(2, in.u32be(), true);
        } else if (op == 9) {
        } else if (op == 5 || op == 13 || op == 41) {
            const std::string name = normalizeBdxId(poolStr());
            const std::string states = op == 13 ? in.cstring(16384) : poolStr();
            if (op == 41) {
                (void)in.word();
                if (isBdxCommandBlock(name)) readBdxCommandNbt(in, pos, bdxCommandModeForName(name), builder);
                else in.skipEntityNbt();
            }
            builder.setBlock(pos[0], pos[1], pos[2], builder.internPalette(name, states, 0, true));
        } else if (op == 7) {
            const std::string name = normalizeBdxId(poolStr());
            const uint16_t aux = in.word();
            builder.setBlock(pos[0], pos[1], pos[2], builder.internPalette(name, {}, aux, true));
        } else if (op == 26) {
            (void)readBdxCommand(in, flagLayout, pos, builder);
        } else if (op == 27) {
            const std::string name = normalizeBdxId(poolStr());
            const uint16_t aux = in.word();
            builder.setBlock(pos[0], pos[1], pos[2], builder.internPalette(name, {}, aux, true));
            (void)readBdxCommand(in, flagLayout, pos, builder);
        } else if (op == 31) {
            pool = in.byte();
        } else if (op == 32 || op == 33) {
            placeRuntime(op == 33 ? 4 : 2);
        } else if (op == 34 || op == 35) {
            placeRuntime(op == 35 ? 4 : 2);
            (void)readBdxCommand(in, flagLayout, pos, builder);
        } else if (op == 36) {
            const uint16_t aux = in.word();
            const uint16_t mode = readBdxCommand(in, flagLayout, pos, builder);
            const char* shell = mode == 1 ? "minecraft:repeating_command_block"
                : (mode == 2 ? "minecraft:chain_command_block" : "minecraft:command_block");
            builder.setBlock(pos[0], pos[1], pos[2], builder.internPalette(shell, {}, aux, true));
        } else if (op == 37 || op == 38) {
            placeRuntime(op == 38 ? 4 : 2);
            skipBdxItems(in);
        } else if (op == 39) {
            skipBdxItems(in);
        } else if (op == 40) {
            const std::string name = normalizeBdxId(poolStr());
            const uint16_t aux = in.word();
            builder.setBlock(pos[0], pos[1], pos[2], builder.internPalette(name, {}, aux, true));
            skipBdxItems(in);
        } else {
            throw Error("bdx_file", "未知 BDX 操作码");
        }
    }
    return builder.finish();
}

std::shared_ptr<const building::ChunkedBlueprint> parseIBuildStream(
    ByteReader& source, std::string format, std::string displayName,
    const std::filesystem::path& spoolPath, const building::BlockMapper& mapper) {
    constexpr const char* kErr = "ibuild_file";
    uint8_t header[kIBuildHeaderBytes];
    source.readExact(header, kIBuildHeaderBytes, kErr);
    if (std::memcmp(header, "ICBUILD\x01", 8) != 0 || readU32Le(header + 8) != 1u)
        throw Error(kErr, "IBuild 文件头魔数或版本无效");
    const std::array<int32_t, 3> dims{
        static_cast<int32_t>(readU32Le(header + 16)),
        static_cast<int32_t>(readU32Le(header + 20)),
        static_cast<int32_t>(readU32Le(header + 24))};
    const std::array<int32_t, 3> origin{
        static_cast<int32_t>(readU32Le(header + 28)),
        static_cast<int32_t>(readU32Le(header + 32)),
        static_cast<int32_t>(readU32Le(header + 36))};
    const uint64_t volume = readU64Le(header + 40);
    const uint32_t paletteCount = readU32Le(header + 48);
    const uint64_t indexCount = readU64Le(header + 52);
    const uint64_t rawCount = readU64Le(header + 60);
    const uint64_t cmdCount = readU64Le(header + 68);
    uint64_t checkVol = 1;
    for (int32_t d : dims) {
        if (d <= 0 || static_cast<uint64_t>(d) > streamingMaxVoxels / checkVol)
            throw Error(kErr, "IBuild 尺寸超出支持范围");
        checkVol *= static_cast<uint64_t>(d);
    }
    if (checkVol != volume || indexCount != volume || paletteCount == 0 || paletteCount > 65536u)
        throw Error(kErr, "IBuild 头部元数据不一致");

    const std::string name = readLenString(source, 4096, kErr);
    building::ChunkedBlueprintBuilder builder(spoolPath, std::move(format),
        name.empty() ? std::move(displayName) : name, mapper);
    builder.setSourceOrigin(origin);

    std::vector<uint32_t> palMap(paletteCount, 0u);
    for (uint32_t i = 0; i < paletteCount; ++i) {
        const std::string entry = readLenString(source, 4U * 1024U * 1024U, kErr);
        const size_t bracket = entry.find('[');
        const std::string_view id = bracket == std::string::npos
            ? std::string_view(entry) : std::string_view(entry).substr(0, bracket);
        const std::string_view states = bracket == std::string::npos
            ? std::string_view{} : std::string_view(entry).substr(bracket);
        palMap[i] = builder.internPalette(id, states, 0, false);
    }

    const bool hasRaw = rawCount > 0;
    if (!hasRaw) builder.setMonotoneY(true);

    // Raw blocks override palette indices at the same coordinate; buffer raw records into builder AFTER indices
    // by writing raw blocks to a lightweight temp list if large, or directly applying after indices.
    struct RawOverride { int32_t x, y, z; uint32_t pal; };
    std::vector<RawOverride> rawOverrides;
    if (hasRaw) {
        rawOverrides.reserve(static_cast<size_t>(std::min<uint64_t>(rawCount, 1024U * 1024U)));
        for (uint64_t i = 0; i < rawCount; ++i) {
            const int32_t rx = source.readLEI32(kErr);
            const int32_t ry = source.readLEI32(kErr);
            const int32_t rz = source.readLEI32(kErr);
            const uint16_t aux = source.readLE16(kErr);
            (void)source.readLEI32(kErr); // legacyId
            const std::string id = readLenString(source, 1024, kErr);
            const std::string stateJson = readLenString(source, 4U * 1024U * 1024U, kErr);
            (void)readLenString(source, 64U * 1024U * 1024U, kErr); // entityJson
            rawOverrides.push_back({rx, ry, rz, builder.internPalette(id, stateJson, aux, true)});
        }
    }

    for (uint64_t i = 0; i < cmdCount; ++i) {
        IBuild::CommandBlock cmd{};
        cmd.position = {source.readLEI32(kErr), source.readLEI32(kErr), source.readLEI32(kErr)};
        cmd.mode = source.readLE16(kErr);
        cmd.flags = source.readU8(kErr);
        (void)source.readU8(kErr);
        cmd.tickDelay = source.readLEI32(kErr);
        cmd.command = readLenString(source, 1024U * 1024U, kErr);
        cmd.lastOutput = readLenString(source, 1024U * 1024U, kErr);
        cmd.name = readLenString(source, 1024U * 1024U, kErr);
        cmd.filteredName = readLenString(source, 1024U * 1024U, kErr);
        builder.addCommandBlock(std::move(cmd));
    }

    std::vector<uint8_t> idxBuf(256U * 1024U);
    const int32_t width = dims[0], length = dims[2];
    int32_t x = 0, y = 0, z = 0;
    int32_t lastCy = 0;
    uint64_t left = volume;
    while (left > 0) {
        const size_t batch = static_cast<size_t>(std::min<uint64_t>(left, idxBuf.size() / 2u));
        source.readExact(idxBuf.data(), batch * 2u, kErr);
        for (size_t i = 0; i < batch; ++i) {
            const uint16_t p = static_cast<uint16_t>(idxBuf[i * 2u] | (uint16_t{idxBuf[i * 2u + 1u]} << 8));
            if (p >= palMap.size()) throw Error(kErr, "IBuild 体素索引越界");
            if (palMap[p] != 0u) builder.setBlock(x, y, z, palMap[p]);
            if (++x == width) {
                x = 0;
                if (++z == length) {
                    z = 0;
                    ++y;
                    if (!hasRaw) {
                        const int32_t cy = y >> 4;
                        if (cy != lastCy) {
                            builder.flushCompletedYSlice(lastCy);
                            lastCy = cy;
                        }
                    }
                }
            }
        }
        left -= batch;
    }

    for (const RawOverride& o : rawOverrides) builder.setBlock(o.x, o.y, o.z, o.pal);

    uint8_t trailer[kIBuildTrailerBytes];
    source.readExact(trailer, kIBuildTrailerBytes, kErr);
    if (std::memcmp(trailer, "ICBEND\x01\x00", 8) != 0) throw Error(kErr, "IBuild 尾部魔数无效");
    return builder.finish();
}

std::shared_ptr<const building::ChunkedBlueprint> parseInfinityStream(
    ByteReader& rawSource, uint64_t totalFileBytes, std::string displayName,
    const std::filesystem::path& spoolPath, const building::BlockMapper& mapper) {
    constexpr const char* kErr = "infinity_file";
    uint8_t prefix[8];
    rawSource.readExact(prefix, 8, kErr);
    if (std::memcmp(prefix, "INFCRYPT", 8) == 0) {
        uint8_t header[kInfinityCryptoHeader];
        std::memcpy(header, prefix, 8);
        rawSource.readExact(header + 8, kInfinityCryptoHeader - 8, kErr);
        const uint64_t cipherLen = readU64Le(header + 24);
        if (totalFileBytes != kInfinityCryptoHeader + cipherLen + kInfinityTagSize)
            throw Error(kErr, "Infinity 加密段长度不匹配");
        const std::string_view nonce(reinterpret_cast<const char*>(header + kInfinityNonceOffset), kInfinityNonceSize);
        const std::string_view aad(reinterpret_cast<const char*>(header), kInfinityCryptoHeader);
        GcmByteReader gcm(rawSource, cipherLen, infinityFormatKey(), nonce, aad, kErr);
        uint8_t innerHead[kInfinityCompHeader];
        gcm.readExact(innerHead, kInfinityCompHeader, kErr);
        if (std::memcmp(innerHead, "INFCOMP\0", 8) != 0)
            throw Error(kErr, "Infinity 内部压缩头无效");
        BrotliByteReader brotli(gcm, kErr);
        auto out = parseIBuildStream(brotli, "infinity", std::move(displayName), spoolPath, mapper);
        // Drain any remaining framing bytes so GCM auth tag is strictly verified.
        uint8_t drain[64];
        while (gcm.readSome(drain, sizeof(drain)) > 0) {}
        gcm.verifyFinished();
        return out;
    }
    if (std::memcmp(prefix, "INFCOMP\0", 8) == 0) {
        uint8_t rest[kInfinityCompHeader - 8];
        rawSource.readExact(rest, sizeof(rest), kErr);
        BrotliByteReader brotli(rawSource, kErr);
        return parseIBuildStream(brotli, "infinity", std::move(displayName), spoolPath, mapper);
    }
    if (std::memcmp(prefix, "ICBUILD\x01", 8) == 0) {
        class PrefixByteReader final : public ByteReader {
        public:
            PrefixByteReader(const uint8_t* head, size_t headLen, ByteReader& tail)
                : head_(head), headLen_(headLen), tail_(tail) {}
            size_t readSome(uint8_t* dst, size_t maxLen) override {
                if (pos_ < headLen_) {
                    const size_t n = std::min(maxLen, headLen_ - pos_);
                    std::memcpy(dst, head_ + pos_, n);
                    pos_ += n;
                    return n;
                }
                return tail_.readSome(dst, maxLen);
            }
        private:
            const uint8_t* head_;
            size_t headLen_, pos_ = 0;
            ByteReader& tail_;
        };
        PrefixByteReader prefixed(prefix, sizeof(prefix), rawSource);
        return parseIBuildStream(prefixed, "infinity", std::move(displayName), spoolPath, mapper);
    }
    throw Error(kErr, "Infinity 文件头魔数无效");
}

} // namespace detail

std::shared_ptr<const building::ChunkedBlueprint> streamReadBuildingFile(
    const std::filesystem::path& filePath, std::string_view extension, std::string displayName,
    const std::filesystem::path& spoolPath, const building::BlockMapper& mapper,
    const Bdx::RuntimeLookup& runtime) {
    FileByteReader file(filePath, "building_file");
    if (file.size() == 0) throw Error("building_file", "建筑文件为空");
    if (extension == "schematic" || extension == "schem") {
        uint8_t probe[2]{0, 0};
        const bool gz = file.size() >= 2 && (file.readExact(probe, 2, "schematic_file"),
            probe[0] == 0x1Fu && probe[1] == 0x8Bu);
        file.rewindTo(0, "schematic_file");
        return detail::parseSchematicStream(file, gz, std::string(extension), std::move(displayName), spoolPath, mapper);
    }
    if (extension == "litematic") {
        uint8_t probe[2]{0, 0};
        const bool gz = file.size() >= 2 && (file.readExact(probe, 2, "litematic_file"),
            probe[0] == 0x1Fu && probe[1] == 0x8Bu);
        file.rewindTo(0, "litematic_file");
        return detail::parseLitematicStream(file, gz, std::move(displayName), spoolPath, mapper);
    }
    if (extension == "bdx") return detail::parseBdxStream(file, std::move(displayName), spoolPath, mapper, runtime);
    if (extension == "ibuild") return detail::parseIBuildStream(file, "ibuild", std::move(displayName), spoolPath, mapper);
    if (extension == "infinity") {
        return detail::parseInfinityStream(file, file.size(), std::move(displayName), spoolPath, mapper);
    }
    throw Error("building_format", "建筑格式尚不支持");
}

std::shared_ptr<const building::ChunkedBlueprint> streamReadBuildingBytes(
    std::span<const uint8_t> bytes, std::string_view extension, std::string displayName,
    const std::filesystem::path& spoolPath, const building::BlockMapper& mapper,
    const Bdx::RuntimeLookup& runtime) {
    if (bytes.empty()) throw Error("building_file", "建筑文件为空");
    MemoryByteReader mem(bytes);
    if (extension == "schematic" || extension == "schem") {
        const bool gz = bytes.size() >= 2 && bytes[0] == 0x1Fu && bytes[1] == 0x8Bu;
        return detail::parseSchematicStream(mem, gz, std::string(extension), std::move(displayName), spoolPath, mapper);
    }
    if (extension == "litematic") {
        const bool gz = bytes.size() >= 2 && bytes[0] == 0x1Fu && bytes[1] == 0x8Bu;
        return detail::parseLitematicStream(mem, gz, std::move(displayName), spoolPath, mapper);
    }
    if (extension == "bdx") return detail::parseBdxStream(mem, std::move(displayName), spoolPath, mapper, runtime);
    if (extension == "ibuild") return detail::parseIBuildStream(mem, "ibuild", std::move(displayName), spoolPath, mapper);
    if (extension == "infinity") {
        return detail::parseInfinityStream(mem, bytes.size(), std::move(displayName), spoolPath, mapper);
    }
    throw Error("building_format", "建筑格式尚不支持");
}

}
