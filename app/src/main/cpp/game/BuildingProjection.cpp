#include "BuildingFeature.h"
#include "BlockData.h"
#include "ResourceRead.h"
#include "Startup.h"
#include "building/BlockTransform.h"
#include "generated/Layout.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <utility>

namespace infinite::game {
namespace {
constexpr std::chrono::milliseconds sampleLifetime{250};
constexpr int32_t horizontalLimit = 30000000, verticalLimit = 4096;
constexpr int64_t minTileSize = 1, maxTileSize = 64;
constexpr int64_t minLayerCount = 1, maxLayerCount = 2048;
constexpr size_t matchBudgetPerTick = 512;
constexpr int32_t chunkEdge = building::ChunkedBlueprint::subchunkEdge;

int32_t coordinate(double value, int32_t limit) {
    if (!std::isfinite(value) || value < -limit || value > limit)
        throw Error("building_coordinate", "投影坐标超出游戏范围");
    return static_cast<int32_t>(std::floor(value));
}

building::Document::Position placement(const cJSON& arguments) {
    const std::array<int32_t, 3> limits{horizontalLimit, verticalLimit, horizontalLimit};
    const std::array<const char*, 3> keys{"x", "y", "z"};
    building::Document::Position result;
    for (size_t axis = 0; axis < result.size(); ++axis) {
        const int64_t value = integerField(&arguments, keys[axis]);
        if (value < -limits[axis] || value > limits[axis]) throw Error("building_coordinate", "投影坐标超出游戏范围");
        result[axis] = static_cast<int32_t>(value);
    }
    return result;
}

void bounds(const building::ChunkedBlueprint& blueprint, building::Document::Position target,
    const building::ProjectionSettings& settings) {
    const building::BlockTransform xform(settings.rotateX, settings.rotateY, blueprint.minimum(), blueprint.maximum());
    const building::Document::Position lo = xform.anchoredMin();
    const building::Document::Position hi = xform.anchoredMax();
    for (size_t axis = 0; axis < target.size(); ++axis) {
        const int64_t low = int64_t{target[axis]} + lo[axis];
        const int64_t high = int64_t{target[axis]} + hi[axis];
        const int32_t limit = axis == 1 ? verticalLimit : horizontalLimit;
        if (low < -limit || high > limit) throw Error("building_coordinate", "建筑边界超出游戏范围");
    }
}

std::vector<uint16_t> parseFaceLayers(const cJSON& arguments, int64_t layerCount) {
    const cJSON* array = cJSON_GetObjectItemCaseSensitive(&arguments, "faceLayers");
    if (!cJSON_IsArray(array)) throw Error("invalid_argument", "faceLayers 需要数组");
    std::vector<uint16_t> layers;
    layers.reserve(static_cast<size_t>(cJSON_GetArraySize(array)));
    for (const cJSON* entry = array->child; entry != nullptr; entry = entry->next) {
        if (!cJSON_IsNumber(entry) || !std::isfinite(entry->valuedouble) ||
            std::floor(entry->valuedouble) != entry->valuedouble)
            throw Error("invalid_argument", "faceLayers 包含无效索引");
        const int64_t index = static_cast<int64_t>(entry->valuedouble);
        if (index < 0 || index >= layerCount) throw Error("invalid_argument", "faceLayers 索引越界");
        layers.push_back(static_cast<uint16_t>(index));
    }
    return layers;
}

struct CachedWorldBlock {
    bool isAir = true;
    building::CanonicalBlock canonical{};
};

uint64_t legacyCacheKey(const void* legacy, uint16_t aux) {
    return (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(legacy)) << 16) ^ aux;
}

building::MatchState classifyWorldCellCached(const void* block,
    const building::ChunkedBlueprint::PaletteEntry& expected,
    std::unordered_map<uint64_t, CachedWorldBlock>& cache) {
    const void* legacy = field<const void*>(block, abi::PlayerEnvironment_blockLegacy);
    if (legacy == nullptr) return building::MatchState::Pending;
    const uint16_t worldAux = field<uint16_t>(block, abi::PlayerEnvironment_blockData);
    const uint64_t key = legacyCacheKey(legacy, worldAux);
    auto [it, inserted] = cache.emplace(key, CachedWorldBlock{});
    if (inserted) {
        const std::string_view worldName = blockName(legacy);
        if (building::isProjectionAir(worldName)) {
            it->second.isAir = true;
        } else {
            it->second.isAir = false;
            it->second.canonical = building::canonicalizeProjectionBlock(worldName, worldAux);
        }
    }
    if (it->second.isAir) return building::MatchState::Pending;
    const building::CanonicalBlock& actual = it->second.canonical;
    if (actual.name != expected.canonical.name) return building::MatchState::WrongBlock;
    if (expected.canonical.variantMatters && actual.variantMatters && actual.aux != expected.canonical.aux)
        return building::MatchState::WrongBlock;
    return building::MatchState::Exact;
}
bool validRelativeAssetPath(std::string_view rel) {
    if (rel.empty() || rel.front() == '/' || rel.front() == '\\') return false;
    if (rel.find('\0') != std::string_view::npos || rel.find("..") != std::string_view::npos) return false;
    return true;
}

std::vector<std::filesystem::path> activePackRoots(const ResourceSource& source, const resource::PackLibrary& library) {
    std::vector<std::filesystem::path> roots;
    if (const auto snap = source.snapshot(); snap != nullptr && !snap->enabled.empty()) {
        roots.reserve(snap->enabled.size());
        for (const auto& entry : snap->enabled) {
            if (!entry.path.empty()) roots.emplace_back(entry.path);
        }
        return roots;
    }
    const auto sel = library.selection();
    roots.reserve(sel.enabled.size());
    for (const auto& pack : sel.enabled) roots.push_back(library.path(pack));
    return roots;
}

bool readDecryptedAsset(const std::filesystem::path& filePath, auth::Session& auth, std::string& output) {
    return ResourceRead::readFile(filePath, auth, output);
}
} // namespace

Json BuildingFeature::projectionMaterials(Startup& startup) {
    ensureProjection();
    const uint64_t iconRev = startup.reload.iconRevision();
    const bool hasPacks = !activePackRoots(startup.source, startup.library).empty();
    std::lock_guard lock(mutex);
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", projection != nullptr);
    cJSON_AddBoolToObject(result.get(), "texturesReady",
        projectionTextures != nullptr && projectionTextureRevision == documentRevision &&
        projectionTextureIconRevision == iconRev);
    setString(result.get(), "documentRevision", std::to_string(documentRevision));
    setString(result.get(), "iconRevision", std::to_string(iconRev));
    cJSON_AddBoolToObject(result.get(), "hasActivePacks", hasPacks);
    if (projection != nullptr) {
        cJSON_AddItemToObject(result.get(), "materials", projection->materialList().release());
    } else {
        cJSON_AddArrayToObject(result.get(), "materials");
    }
    return result;
}

Json BuildingFeature::readProjectionPackAsset(Startup& startup, const cJSON& arguments, std::string& output) const {
    output.clear();
    const bool checkOnly = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(&arguments, "checkOnly"));
    std::vector<std::string> candidates;
    if (const cJSON* paths = cJSON_GetObjectItemCaseSensitive(&arguments, "paths"); cJSON_IsArray(paths)) {
        for (const cJSON* item = paths->child; item != nullptr; item = item->next) {
            if (!cJSON_IsString(item) || item->valuestring == nullptr) continue;
            if (!validRelativeAssetPath(item->valuestring)) throw Error("invalid_argument", "资源路径不合法");
            candidates.emplace_back(item->valuestring);
        }
    } else {
        const std::string single = stringField(&arguments, "path");
        if (!validRelativeAssetPath(single)) throw Error("invalid_argument", "资源路径不合法");
        candidates.push_back(single);
    }
    const std::vector<std::filesystem::path> roots = activePackRoots(startup.source, startup.library);
    std::string matched;
    bool found = false;
    std::error_code ec;
    for (const auto& root : roots) {
        for (const std::string& rel : candidates) {
            const std::filesystem::path full = root / rel;
            if (!std::filesystem::is_regular_file(full, ec) || ec) {
                ec.clear();
                continue;
            }
            if (checkOnly || readDecryptedAsset(full, startup.authentication, output)) {
                matched = rel;
                found = true;
                break;
            }
        }
        if (found) break;
    }
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "found", found);
    if (found) {
        setString(result.get(), "matchedPath", matched);
        cJSON_AddNumberToObject(result.get(), "size", static_cast<double>(output.size()));
    }
    return result;
}

Json BuildingFeature::uploadProjectionTextures(Startup& startup, const cJSON& arguments, std::span<const uint8_t> input) {
    const std::string expectedDoc = stringField(&arguments, "documentRevision");
    const int64_t tileSize = integerField(&arguments, "tileSize");
    const int64_t layerCount = integerField(&arguments, "layerCount");
    if (tileSize < minTileSize || tileSize > maxTileSize) throw Error("invalid_argument", "贴图尺寸超出范围");
    if (layerCount < minLayerCount || layerCount > maxLayerCount) throw Error("invalid_argument", "贴图层数超出范围");
    const size_t expectedBytes = static_cast<size_t>(layerCount) * static_cast<size_t>(tileSize) *
        static_cast<size_t>(tileSize) * 4U;
    if (input.size() != expectedBytes) throw Error("invalid_argument", "贴图像素字节长度不匹配");
    std::vector<uint16_t> faceLayers = parseFaceLayers(arguments, layerCount);

    auto pack = std::make_shared<render::ProjectionTexturePack>();
    pack->tileSize = static_cast<int32_t>(tileSize);
    pack->layerCount = static_cast<int32_t>(layerCount);
    pack->materialFaceLayers = std::move(faceLayers);
    pack->rgbaLayers.assign(input.begin(), input.end());

    const uint64_t iconRev = startup.reload.iconRevision();
    uint64_t version = 0;
    {
        std::lock_guard lock(mutex);
        if (blueprint == nullptr || projection == nullptr || expectedDoc != std::to_string(documentRevision))
            throw Error("building_revision", "建筑文件已变化");
        if (pack->materialFaceLayers.size() != blueprint->palette().size() * 6U)
            throw Error("invalid_argument", "贴图面索引数量与材质数不匹配");
        version = ++projectionTextureVersion;
        pack->version = version;
        projectionTextures = pack;
        projectionTextureRevision = documentRevision;
        projectionTextureIconRevision = iconRev;
    }

    Json result = object();
    cJSON_AddBoolToObject(result.get(), "uploaded", true);
    cJSON_AddNumberToObject(result.get(), "tileSize", static_cast<double>(tileSize));
    cJSON_AddNumberToObject(result.get(), "layerCount", static_cast<double>(layerCount));
    setString(result.get(), "version", std::to_string(version));
    return result;
}

Json BuildingFeature::playerPosition(Startup& startup) const {
    if (!startup.clients.ready() || !startup.worlds.ready() ||
        !startup.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial))
        throw Error("building_unavailable", "读取玩家位置需要世界与角色位置入口");
    return startup.update.read([&startup](void* game) {
        if (!startup.visibleWorld) throw Error("building_unavailable", "游戏当前已暂停");
        void* actor = startup.clients.player(startup.clients.primary(game));
        if (!actor) throw Error("player_unavailable", "当前没有玩家");
        const PlayerEnvironment::Position feet = startup.playerEnvironment.playerPosition(actor);
        Json result = object();
        cJSON_AddNumberToObject(result.get(), "x", coordinate(feet.point[0], horizontalLimit));
        cJSON_AddNumberToObject(result.get(), "y", coordinate(feet.feetY, verticalLimit));
        cJSON_AddNumberToObject(result.get(), "z", coordinate(feet.point[2], horizontalLimit));
        return result;
    }, std::chrono::milliseconds{700});
}

Json BuildingFeature::place(Startup& startup, const cJSON& arguments) {
    const std::string expected = stringField(&arguments, "revision");
    const std::string anchor = stringField(&arguments, "anchor");
    if (anchor != "player" && anchor != "coordinates") throw Error("invalid_argument", "未知投影定位方式");
    building::Document::Position target{};
    if (anchor == "coordinates") target = placement(arguments);
    if (!startup.camera.ready() || !startup.render.ready() || !startup.clients.ready() ||
        !startup.worlds.ready() || !startup.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial))
        throw Error("building_unavailable", "建筑投影需要世界、相机、渲染与角色位置入口");
    if (ensureProjection() == nullptr) throw Error("building_revision", "建筑文件已变化");
    const uint64_t worldRevision = startup.worlds.revision();
    const uint64_t authorization = startup.authentication.resourceGeneration();
    return startup.update.write([this, &startup, expected, anchor, target, worldRevision, authorization](void* game) mutable {
        if (!startup.visibleWorld) throw Error("building_unavailable", "游戏当前已暂停");
        void* actor = startup.clients.player(startup.clients.primary(game));
        if (!actor) throw Error("player_unavailable", "当前没有玩家");
        const PlayerEnvironment::Position feet = startup.playerEnvironment.playerPosition(actor);
        if (anchor == "player") target = {coordinate(feet.point[0], horizontalLimit),
            coordinate(feet.feetY, verticalLimit), coordinate(feet.point[2], horizontalLimit)};
        Json result{nullptr, cJSON_Delete};
        startup.authentication.publishResources(authorization, [&] {
            startup.worlds.requireRevision(worldRevision);
            std::lock_guard lock(mutex);
            if (!startup.visibleWorld) throw Error("building_unavailable", "游戏当前已暂停");
            if (!blueprint || !projection || expected != std::to_string(revision))
                throw Error("building_revision", "建筑文件已变化");
            bounds(*blueprint, target, settings);
            origin = target;
            world = worldRevision;
            projecting = true;
            ++projectionRenderId;
            projection->resetMatches();
            projectionMatchChunkCursor = 0;
            projectionMatchCellCursor = 0;
            printer.cellCooldowns.clear();
            printer.nextStats = {};
            ++revision;
            sampled = std::chrono::steady_clock::now();
            result = describe();
        });
        return result;
    }, std::chrono::milliseconds{700});
}

void BuildingFeature::advanceProjectionMatch(Startup& startup, void* game) {
    if (!startup.playerEnvironment.ready(PlayerEnvironment::Kind::Blocks)) return;
    std::shared_ptr<building::ChunkedProjection> source;
    building::Document::Position anchor{};
    int rotX = 0, rotY = 0;
    uint64_t expectedDoc = 0;
    uint64_t expectedWorld = 0;
    size_t chunkCursor = 0, cellCursor = 0;
    {
        std::lock_guard lock(mutex);
        if (!projecting || projection == nullptr || projection->count() == 0) return;
        source = projection;
        anchor = origin;
        rotX = settings.rotateX;
        rotY = settings.rotateY;
        expectedDoc = documentRevision;
        expectedWorld = world;
        chunkCursor = projectionMatchChunkCursor;
        cellCursor = projectionMatchCellCursor;
    }

    void* client = startup.clients.primary(game);
    void* actor = startup.clients.player(client);
    if (actor == nullptr) return;
    PlayerEnvironment& env = startup.playerEnvironment;
    void* dim = reinterpret_cast<void*(*)(void*)>(env.dimension)(actor);
    const PlayerEnvironment::BlockSource blocks = env.openBlocks(client, dim);
    if (blocks.error != nullptr) return;

    const building::ChunkedBlueprint& bp = source->blueprint();
    const building::BlockTransform xform(rotX, rotY, bp.minimum(), bp.maximum());
    const building::Document::Position effOrigin = xform.effectiveOrigin(anchor);
    const auto& palette = bp.palette();
    std::unordered_map<uint64_t, CachedWorldBlock> legacyCache;
    legacyCache.reserve(64);
    std::vector<building::ChunkedProjection::MatchUpdate> updates;
    updates.reserve(matchBudgetPerTick);

    size_t budgetUsed = 0;
    if (env.ready(PlayerEnvironment::Kind::Spatial)) {
        const PlayerEnvironment::Position feet = env.playerPosition(actor);
        const int32_t px = static_cast<int32_t>(std::floor(feet.point[0])) - effOrigin[0];
        const int32_t py = static_cast<int32_t>(std::floor(feet.feetY)) - effOrigin[1];
        const int32_t pz = static_cast<int32_t>(std::floor(feet.point[2])) - effOrigin[2];
        const int32_t pcx = building::ChunkedBlueprint::floorDiv16(px);
        const int32_t pcy = building::ChunkedBlueprint::floorDiv16(py);
        const int32_t pcz = building::ChunkedBlueprint::floorDiv16(pz);
        for (int32_t dy = -1; dy <= 1 && budgetUsed < matchBudgetPerTick / 2; ++dy) {
            for (int32_t dz = -1; dz <= 1 && budgetUsed < matchBudgetPerTick / 2; ++dz) {
                for (int32_t dx = -1; dx <= 1 && budgetUsed < matchBudgetPerTick / 2; ++dx) {
                    const std::array<int32_t, 3> origC = xform.inverseCoord({pcx + dx, pcy + dy, pcz + dz});
                    const std::optional<uint32_t> dir = bp.findChunk(origC[0], origC[1], origC[2]);
                    if (!dir) continue;
                    const auto chunk = source->getResident(*dir);
                    if (!chunk) continue;
                    const std::array<int32_t, 3> rc = xform.applyCoord(chunk->coord);
                    const int32_t bx = rc[0] * chunkEdge;
                    const int32_t by = rc[1] * chunkEdge;
                    const int32_t bz = rc[2] * chunkEdge;
                    for (uint16_t localIdx : chunk->nonAirIndices) {
                        if (budgetUsed >= matchBudgetPerTick / 2) break;
                        const std::array<int32_t, 3> rlc = xform.applyLocal(
                            {localIdx & 15, (localIdx >> 8) & 15, (localIdx >> 4) & 15});
                        const int32_t rx = bx + rlc[0], ry = by + rlc[1], rz = bz + rlc[2];
                        const int32_t ddx = rx - px, ddy = ry - py, ddz = rz - pz;
                        if (ddx * ddx + ddy * ddy + ddz * ddz > 36) continue;
                        const uint32_t palId = chunk->grid[localIdx];
                        if (palId == 0u) continue;
                        const PlayerEnvironment::BlockPos pos{effOrigin[0] + rx, effOrigin[1] + ry, effOrigin[2] + rz};
                        const PlayerEnvironment::BlockView view = env.readBlock(blocks, pos);
                        const building::MatchState state = view.error == nullptr
                            ? classifyWorldCellCached(view.block, palette[palId - 1u], legacyCache)
                            : building::MatchState::Pending;
                        updates.push_back({*dir, localIdx, state});
                        ++budgetUsed;
                    }
                }
            }
        }
    }

    const std::vector<uint32_t> residentDirs = source->residentDirIndices();
    if (!residentDirs.empty()) {
        if (chunkCursor >= residentDirs.size()) {
            chunkCursor = 0;
            cellCursor = 0;
        }
        size_t chunksVisited = 0;
        while (budgetUsed < matchBudgetPerTick && chunksVisited < residentDirs.size()) {
            const uint32_t dir = residentDirs[chunkCursor];
            const auto chunk = source->getResident(dir);
            if (!chunk || cellCursor >= chunk->nonAirIndices.size()) {
                chunkCursor = (chunkCursor + 1) % residentDirs.size();
                cellCursor = 0;
                ++chunksVisited;
                continue;
            }
            const std::array<int32_t, 3> rc = xform.applyCoord(chunk->coord);
            const int32_t bx = rc[0] * chunkEdge;
            const int32_t by = rc[1] * chunkEdge;
            const int32_t bz = rc[2] * chunkEdge;
            while (budgetUsed < matchBudgetPerTick && cellCursor < chunk->nonAirIndices.size()) {
                const uint16_t localIdx = chunk->nonAirIndices[cellCursor++];
                const uint32_t palId = chunk->grid[localIdx];
                if (palId == 0u) continue;
                const std::array<int32_t, 3> rlc = xform.applyLocal(
                    {localIdx & 15, (localIdx >> 8) & 15, (localIdx >> 4) & 15});
                const PlayerEnvironment::BlockPos pos{
                    effOrigin[0] + bx + rlc[0], effOrigin[1] + by + rlc[1], effOrigin[2] + bz + rlc[2]};
                const PlayerEnvironment::BlockView view = env.readBlock(blocks, pos);
                const building::MatchState state = view.error == nullptr
                    ? classifyWorldCellCached(view.block, palette[palId - 1u], legacyCache)
                    : building::MatchState::Pending;
                updates.push_back({dir, localIdx, state});
                ++budgetUsed;
            }
            if (cellCursor >= chunk->nonAirIndices.size()) {
                chunkCursor = (chunkCursor + 1) % residentDirs.size();
                cellCursor = 0;
                ++chunksVisited;
            }
        }
    }

    {
        std::lock_guard lock(mutex);
        if (!projecting || projection != source || documentRevision != expectedDoc ||
            world != expectedWorld || origin != anchor ||
            settings.rotateX != rotX || settings.rotateY != rotY) return;
        projectionMatchChunkCursor = chunkCursor;
        projectionMatchCellCursor = cellCursor;
    }
    source->applyMatchUpdates(updates);
}

void BuildingFeature::tick(Startup& startup, void* game) {
    advanceUndoCapture(startup, game);
    advanceExecution(startup, game);
    advanceWorldExport(startup, game);
    advanceMusic(startup, game);
    const bool admitted = startup.authentication.authorized();
    bool active = false;
    {
        std::lock_guard lock(mutex);
        if (!projecting) {
            if (printer.pending) cancelPrinterWork(startup);
            return;
        }
        if (!startup.visibleWorld || !admitted || world != startup.worlds.revision()) {
            projecting = false;
            cancelPrinterWork(startup);
            return;
        }
        void* actor = startup.clients.player(startup.clients.primary(game));
        if (!actor) {
            projecting = false;
            cancelPrinterWork(startup);
            return;
        }
        sampled = std::chrono::steady_clock::now();
        active = true;
    }
    if (active) {
        advanceProjectionMatch(startup, game);
        advanceProjectionPrinter(startup, game);
    }
}

bool BuildingFeature::renders() const {
    std::lock_guard lock(mutex);
    return projecting;
}

void BuildingFeature::draw(Startup& startup, const FeatureRender& frame) {
    std::shared_ptr<building::ChunkedProjection> source;
    std::shared_ptr<const render::ProjectionTexturePack> textures;
    building::ProjectionSettings style;
    building::Document::Position offset;
    uint64_t renderId = 0;
    {
        std::lock_guard lock(mutex);
        if (!projecting || projection == nullptr || frame.world != world ||
            std::chrono::steady_clock::now() - sampled > sampleLifetime) {
            startup.worldBatch.clearProjectionChunks();
            return;
        }
        source = projection;
        textures = projectionTextures;
        style = settings;
        offset = origin;
        renderId = projectionRenderId;
    }
    startup.worldBatch.drawProjectionChunks(frame.view, *source, offset, style,
        renderId, textures.get(), frame.viewport);
}

}
