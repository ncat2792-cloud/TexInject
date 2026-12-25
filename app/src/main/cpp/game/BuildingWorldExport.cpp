#include "BuildingFeature.h"
#include "BlockData.h"
#include "Startup.h"
#include "core/Json.h"
#include "formats/StreamingWriters.h"
#include "generated/Layout.h"
#include "platform/crypto/Crypto.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <fstream>
#include <unordered_map>

namespace infinite::game {
namespace {
constexpr int32_t horizontalLimit = 30000000;
constexpr int32_t verticalLimit = 4096;
constexpr uint64_t maximumWorldExportBlocks = 1000000000ULL;
constexpr int32_t regionChunks = 3; // 3x3 subchunks = 48x48 blocks
constexpr int32_t subchunkEdge = 16;
constexpr std::chrono::milliseconds tickScanBudget{3};
constexpr std::chrono::milliseconds tickingSettleDelay{2000};
constexpr size_t maxBufferExportBytes = 1024U * 1024U * 1024U;

int32_t coordinate(const cJSON& arguments, const char* key, int32_t limit) {
    const int64_t value = integerField(&arguments, key);
    if (value < -limit || value > limit) throw Error("building_coordinate", "导出坐标超出游戏范围");
    return static_cast<int32_t>(value);
}

uint64_t exportVolume(const std::array<int32_t, 3>& dimensions) {
    uint64_t volume = 1;
    for (int32_t dimension : dimensions) {
        if (dimension <= 0 || static_cast<uint64_t>(dimension) > maximumWorldExportBlocks / volume)
            throw Error("building_export_size", "导出区域超过 10 亿体素上限");
        volume *= static_cast<uint64_t>(dimension);
    }
    return volume;
}

bool isExportAir(std::string_view id) {
    return id.empty() || id == "air" || id == "minecraft:air" ||
        id == "minecraft:cave_air" || id == "minecraft:void_air";
}

std::string exportFormat(const cJSON& arguments) {
    const cJSON* value = cJSON_GetObjectItemCaseSensitive(&arguments, "format");
    if (!value) return "ibuild";
    if (!cJSON_IsString(value)) throw Error("building_export_format", "导出格式必须为字符串");
    const std::string format = value->valuestring;
    if (format != "ibuild" && format != "infinity" && format != "schematic" &&
        format != "schem" && format != "litematic" && format != "bdx")
        throw Error("building_export_format", "世界区域导出格式仅支持 ibuild、infinity、schematic、schem、litematic 和 bdx");
    return format;
}

std::string randomHexUuid() {
    static constexpr char hex[] = "0123456789abcdef";
    const std::string bytes = crypto::random(16);
    std::string out;
    out.reserve(32);
    for (unsigned char b : bytes) {
        out.push_back(hex[b >> 4]);
        out.push_back(hex[b & 0x0F]);
    }
    return out;
}

void setupRegionCursor(int32_t rx, int32_t rz, [[maybe_unused]] int32_t maxCx, [[maybe_unused]] int32_t maxCz,
    int32_t& curCx, int32_t& curCy, int32_t& curCz) {
    curCx = rx * regionChunks;
    curCz = rz * regionChunks;
    curCy = 0;
    assert(curCx <= maxCx && curCz <= maxCz);
}

bool advanceCursor(int32_t& curRx, int32_t& curRz, int32_t maxRx, int32_t maxRz,
    int32_t& curCx, int32_t& curCy, int32_t& curCz,
    int32_t maxCx, int32_t maxCy, int32_t maxCz, bool& changedRegion) {
    changedRegion = false;
    const int32_t regEndCx = std::min(maxCx, curRx * regionChunks + regionChunks - 1);
    const int32_t regEndCz = std::min(maxCz, curRz * regionChunks + regionChunks - 1);
    if (++curCy <= maxCy) return true;
    curCy = 0;
    if (++curCx <= regEndCx) return true;
    curCx = curRx * regionChunks;
    if (++curCz <= regEndCz) return true;
    changedRegion = true;
    const bool reverse = (curRz & 1) != 0;
    if (!reverse) {
        if (curRx < maxRx) {
            ++curRx;
            setupRegionCursor(curRx, curRz, maxCx, maxCz, curCx, curCy, curCz);
            return true;
        }
    } else {
        if (curRx > 0) {
            --curRx;
            setupRegionCursor(curRx, curRz, maxCx, maxCz, curCx, curCy, curCz);
            return true;
        }
    }
    if (++curRz > maxRz) return false;
    curRx = (curRz & 1) != 0 ? maxRx : 0;
    setupRegionCursor(curRx, curRz, maxCx, maxCz, curCx, curCy, curCz);
    return true;
}

} // namespace

Json BuildingFeature::describeWorldExport() const {
    Json result = object();
    const char* state = "idle";
    switch (worldExport.state) {
    case WorldExport::State::Idle: state = "idle"; break;
    case WorldExport::State::Capturing: state = "capturing"; break;
    case WorldExport::State::Ready: state = "ready"; break;
    case WorldExport::State::Failed: state = "failed"; break;
    case WorldExport::State::Cancelled: state = "cancelled"; break;
    }
    setString(result.get(), "state", state);
    setString(result.get(), "format", worldExport.format);
    cJSON_AddNumberToObject(result.get(), "completed", static_cast<double>(worldExport.scanned));
    cJSON_AddNumberToObject(result.get(), "total", static_cast<double>(worldExport.total));
    cJSON_AddNumberToObject(result.get(), "nonAirBlocks", static_cast<double>(worldExport.nonAirCount));
    setString(result.get(), "error", worldExport.error);
    return result;
}

Json BuildingFeature::worldExportStatus() const {
    std::lock_guard lock(mutex);
    return describeWorldExport();
}

Json BuildingFeature::beginWorldExport(Startup& startup, const cJSON& arguments) {
    if (!startup.visibleWorld || !startup.clients.ready() || !startup.worlds.identityReady() ||
        !startup.playerEnvironment.ready(PlayerEnvironment::Kind::Blocks))
        throw Error("building_export_unavailable", "世界区域导出需要游戏、世界身份与方块读取入口");

    const std::array<const char*, 3> minimumKeys{"minX", "minY", "minZ"};
    const std::array<const char*, 3> maximumKeys{"maxX", "maxY", "maxZ"};
    const std::array<int32_t, 3> limits{horizontalLimit, verticalLimit, horizontalLimit};
    std::array<int32_t, 3> minimum{}, maximum{}, dimensions{};
    for (size_t axis = 0; axis < 3; ++axis) {
        minimum[axis] = coordinate(arguments, minimumKeys[axis], limits[axis]);
        maximum[axis] = coordinate(arguments, maximumKeys[axis], limits[axis]);
        if (maximum[axis] < minimum[axis]) throw Error("building_coordinate", "导出区域的最大坐标小于最小坐标");
        dimensions[axis] = static_cast<int32_t>(int64_t{maximum[axis]} - minimum[axis] + 1);
    }

    const uint64_t total = exportVolume(dimensions);
    const std::string format = exportFormat(arguments);
    const std::filesystem::path spoolPath = nextSpoolPath("export");

    WorldExport next;
    next.state = WorldExport::State::Capturing;
    next.world = startup.worlds.revision();
    next.authorization = startup.authentication.resourceGeneration();
    next.minimum = minimum;
    next.maximum = maximum;
    next.dimensions = dimensions;
    next.total = total;
    next.format = format;
    next.maxCx = (dimensions[0] - 1) >> 4;
    next.maxCy = (dimensions[1] - 1) >> 4;
    next.maxCz = (dimensions[2] - 1) >> 4;
    next.maxRx = next.maxCx / regionChunks;
    next.maxRz = next.maxCz / regionChunks;
    setupRegionCursor(0, 0, next.maxCx, next.maxCz, next.curCx, next.curCy, next.curCz);
    next.builder = std::make_unique<building::ChunkedBlueprintBuilder>(spoolPath, format, "World Export", mapper());
    next.builder->setSourceOrigin(minimum);

    std::lock_guard lock(mutex);
    if (worldExport.state == WorldExport::State::Capturing)
        throw Error("building_export_busy", "当前世界区域仍在导出");
    worldExport = std::move(next);
    return describeWorldExport();
}

Json BuildingFeature::cancelWorldExport() {
    std::lock_guard lock(mutex);
    if (worldExport.state == WorldExport::State::Capturing) {
        worldExport.state = WorldExport::State::Cancelled;
        worldExport.builder.reset();
        worldExport.result.reset();
    }
    return describeWorldExport();
}

Json BuildingFeature::writeWorldExportFile(const cJSON& arguments) const {
    const std::string outPath = stringField(&arguments, "path");
    if (outPath.empty()) throw Error("building_file", "导出路径为空");
    std::shared_ptr<const building::ChunkedBlueprint> source;
    std::string fmt;
    {
        std::lock_guard lock(mutex);
        if (worldExport.state != WorldExport::State::Ready || worldExport.result == nullptr)
            throw Error("building_export_incomplete", "世界区域导出尚未完成");
        source = worldExport.result;
        fmt = optionalString(&arguments, "format");
        if (fmt.empty()) fmt = worldExport.format;
    }
    const uint64_t bytes = formats::streamWriteBlueprintFile(*source, fmt, outPath);
    Json result = object();
    setString(result.get(), "format", fmt);
    setString(result.get(), "path", outPath);
    cJSON_AddNumberToObject(result.get(), "bytes", static_cast<double>(bytes));
    return result;
}

Json BuildingFeature::writeWorldExport(std::string& output) const {
    std::shared_ptr<const building::ChunkedBlueprint> source;
    std::string fmt;
    std::filesystem::path tmpPath;
    {
        std::lock_guard lock(mutex);
        if (worldExport.state != WorldExport::State::Ready || worldExport.result == nullptr)
            throw Error("building_export_incomplete", "世界区域导出尚未完成");
        source = worldExport.result;
        fmt = worldExport.format;
        tmpPath = spoolDir / ("export-bytes-" + std::to_string(worldExport.world) + ".bin");
    }
    struct TempGuard {
        std::filesystem::path p;
        ~TempGuard() { std::error_code ec; std::filesystem::remove(p, ec); }
    } guard{tmpPath};
    const uint64_t bytes = formats::streamWriteBlueprintFile(*source, fmt, tmpPath);
    if (bytes > maxBufferExportBytes) throw Error("building_file", "导出文件过大，请使用直接写盘接口");
    output.resize(static_cast<size_t>(bytes));
    std::ifstream in(tmpPath, std::ios::binary);
    if (!in.read(output.data(), static_cast<std::streamsize>(bytes)))
        throw Error("building_file", "读取临时导出文件失败");
    Json result = object();
    setString(result.get(), "format", fmt);
    cJSON_AddNumberToObject(result.get(), "bytes", static_cast<double>(bytes));
    return result;
}

void BuildingFeature::advanceWorldExport(Startup& startup, void* game) {
    std::lock_guard lock(mutex);
    if (worldExport.state != WorldExport::State::Capturing || worldExport.builder == nullptr) return;
    const auto sendExportRpc = [&](Startup& st, void* player, uint64_t expectedWorld, uint64_t authorization,
        std::span<const std::string> batch) -> bool {
        if (!st.buildingRpc.ready() || !st.inventoryPort.native.hasSender()) return false;
        const std::string uuid = randomHexUuid();
        return st.buildingRpc.send(player, batch, uuid,
            [&](size_t, const std::function<void()>& transmit) {
                bool sent = false;
                try {
                    st.authentication.publishResources(authorization, [&] {
                        if (!st.visibleWorld || st.worlds.revision() != expectedWorld) return;
                        transmit();
                        sent = true;
                    });
                } catch (const Error& err) {
                    if (err.code != "auth_required" && err.code != "auth_capability" && err.code != "auth_changed") throw;
                }
                return sent;
            });
    };
    const auto fail = [&](std::string reason, void* player) {
        if (worldExport.tickingUsed && player != nullptr) {
            const std::array<std::string, 1> clean{"/tickingarea remove infinitecz_export"};
            sendExportRpc(startup, player, worldExport.world, worldExport.authorization, clean);
        }
        worldExport.state = WorldExport::State::Failed;
        worldExport.error = std::move(reason);
        worldExport.builder.reset();
        worldExport.result.reset();
    };

    if (!startup.visibleWorld || !startup.authentication.authorized() ||
        startup.authentication.resourceGeneration() != worldExport.authorization) {
        fail("authorization_or_world_unavailable", nullptr);
        return;
    }
    if (startup.worlds.revision() != worldExport.world) {
        fail("world_changed", nullptr);
        return;
    }
    const std::optional<WorldSession::Snapshot> identity = startup.worlds.snapshot(game);
    if (!identity) {
        fail("player_unavailable", nullptr);
        return;
    }

    const auto tickStart = std::chrono::steady_clock::now();
    if (worldExport.regionTickingSent && tickStart < worldExport.settleUntil) return;

    void* client = startup.clients.primary(game);
    PlayerEnvironment& env = startup.playerEnvironment;
    void* dim = reinterpret_cast<void*(*)(void*)>(env.dimension)(identity->player);
    const PlayerEnvironment::BlockSource blocks = env.openBlocks(client, dim);
    if (blocks.error != nullptr) {
        fail(blocks.error, identity->player);
        return;
    }

    std::unordered_map<uint64_t, uint32_t> legacyPaletteCache;
    legacyPaletteCache.reserve(128);

    while (true) {
        const int32_t rx0 = worldExport.curCx * subchunkEdge;
        const int32_t ry0 = worldExport.curCy * subchunkEdge;
        const int32_t rz0 = worldExport.curCz * subchunkEdge;
        const int32_t rx1 = std::min(worldExport.dimensions[0] - 1, rx0 + subchunkEdge - 1);
        const int32_t ry1 = std::min(worldExport.dimensions[1] - 1, ry0 + subchunkEdge - 1);
        const int32_t rz1 = std::min(worldExport.dimensions[2] - 1, rz0 + subchunkEdge - 1);

        uint64_t subNonAir = 0;
        bool unloaded = false;
        for (int32_t ry = ry0; ry <= ry1 && !unloaded; ++ry) {
            const int32_t wy = worldExport.minimum[1] + ry;
            for (int32_t rz = rz0; rz <= rz1 && !unloaded; ++rz) {
                const int32_t wz = worldExport.minimum[2] + rz;
                for (int32_t rx = rx0; rx <= rx1; ++rx) {
                    const int32_t wx = worldExport.minimum[0] + rx;
                    const PlayerEnvironment::BlockView view = env.readBlock(blocks, {wx, wy, wz});
                    if (view.error != nullptr || view.block == nullptr) {
                        unloaded = true;
                        break;
                    }
                    const void* legacy = field<const void*>(view.block, abi::PlayerEnvironment_blockLegacy);
                    if (legacy == nullptr) continue;
                    const uint16_t aux = field<uint16_t>(view.block, abi::PlayerEnvironment_blockData);
                    const uint64_t key = (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(legacy)) << 16) ^ aux;
                    auto [it, inserted] = legacyPaletteCache.emplace(key, 0u);
                    if (inserted) {
                        const std::string_view name = blockName(legacy);
                        if (!isExportAir(name)) {
                            std::string fullName(name);
                            if (fullName.find(':') == std::string::npos) fullName.insert(0, "minecraft:");
                            it->second = worldExport.builder->internPalette(fullName, {}, aux, true);
                        }
                    }
                    if (it->second != 0u) {
                        worldExport.builder->setBlock(rx, ry, rz, it->second);
                        ++subNonAir;
                    }
                }
            }
        }

        if (unloaded) {
            if (!worldExport.regionTickingSent && startup.buildingRpc.ready()) {
                const int32_t wx0 = worldExport.minimum[0] + worldExport.curRx * regionChunks * subchunkEdge;
                const int32_t wz0 = worldExport.minimum[2] + worldExport.curRz * regionChunks * subchunkEdge;
                const int32_t wx1 = std::min(worldExport.maximum[0], wx0 + regionChunks * subchunkEdge - 1);
                const int32_t wz1 = std::min(worldExport.maximum[2], wz0 + regionChunks * subchunkEdge - 1);
                const std::array<std::string, 2> cmds{
                    "/tickingarea remove infinitecz_export",
                    "/tickingarea add " + std::to_string(wx0) + " " + std::to_string(worldExport.minimum[1]) + " " +
                        std::to_string(wz0) + " " + std::to_string(wx1) + " " + std::to_string(worldExport.maximum[1]) +
                        " " + std::to_string(wz1) + " infinitecz_export true"
                };
                if (sendExportRpc(startup, identity->player, worldExport.world, worldExport.authorization, cmds)) {
                    worldExport.regionTickingSent = true;
                    worldExport.tickingUsed = true;
                    worldExport.settleUntil = std::chrono::steady_clock::now() + tickingSettleDelay;
                    return;
                }
            }
            fail("block_unavailable_or_chunk_unloaded", identity->player);
            return;
        }

        worldExport.builder->flushSubchunk(worldExport.curCx, worldExport.curCy, worldExport.curCz);
        const uint64_t subCount = static_cast<uint64_t>(rx1 - rx0 + 1) *
            static_cast<uint64_t>(ry1 - ry0 + 1) * static_cast<uint64_t>(rz1 - rz0 + 1);
        worldExport.scanned += subCount;
        worldExport.nonAirCount += subNonAir;

        bool changedRegion = false;
        const bool more = advanceCursor(worldExport.curRx, worldExport.curRz, worldExport.maxRx, worldExport.maxRz,
            worldExport.curCx, worldExport.curCy, worldExport.curCz,
            worldExport.maxCx, worldExport.maxCy, worldExport.maxCz, changedRegion);
        if (changedRegion) worldExport.regionTickingSent = false;
        if (!more) {
            if (worldExport.tickingUsed) {
                const std::array<std::string, 1> clean{"/tickingarea remove infinitecz_export"};
                sendExportRpc(startup, identity->player, worldExport.world, worldExport.authorization, clean);
            }
            try {
                worldExport.result = worldExport.builder->finish();
                worldExport.builder.reset();
                worldExport.state = WorldExport::State::Ready;
            } catch (const Error& err) {
                fail(err.code, identity->player);
            }
            return;
        }
        if (std::chrono::steady_clock::now() - tickStart >= tickScanBudget) return;
    }
}

}
