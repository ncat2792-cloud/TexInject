#include "PlayerEnvironment.h"
#include "ActorComponents.h"
#include "BlockData.h"
#include "Startup.h"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace infinite::game {
namespace {

using atlas::Terrain;
using atlas::Point;
using BlockPos = PlayerEnvironment::BlockPos;
using BlockReader = const void*(*)(void*, const BlockPos*);
constexpr int32_t maximumCells = 64;
constexpr int32_t nearRadius = 12;
constexpr int32_t surfaceRadius = 48;
constexpr int32_t walkingRadius = 3;
constexpr int32_t bandMargin = 2;
constexpr int32_t headroom = 2;
constexpr int32_t nightStart = 13000;
constexpr int32_t nightEnd = 23000;
constexpr std::chrono::microseconds tickBudget(1200);

std::string_view localName(std::string_view name) {
    const size_t split = name.find(':');
    if (split != name.npos) name.remove_prefix(split + 1);
    return name;
}

bool contains(std::string_view name, std::string_view part) {
    return name.find(part) != name.npos;
}

const void* definition(const void* block) {
    if (!block) throw Error("atlas_block", "图志采样缺少方块");
    const void* legacy = field<const void*>(block, abi::PlayerEnvironment_blockLegacy);
    if (!legacy) throw Error("atlas_block", "图志采样缺少方块定义");
    return legacy;
}

bool isNatural(std::string_view name, int32_t legacy) {
    constexpr std::string_view solid[] = {"stone", "deepslate", "dirt", "granite", "diorite", "andesite",
        "tuff", "dripstone_block", "gravel", "sandstone", "calcite", "bedrock", "grass_block"};
    if (name == "grass" && legacy == 2) return true;
    if (contains(name, "_ore")) return true;
    return std::find(std::begin(solid), std::end(solid), name) != std::end(solid);
}

Terrain ground(std::string_view name) {
    if (name == "water" || name == "flowing_water" || name == "bubble_column") return Terrain::Water;
    if (name == "lava" || name == "flowing_lava") return Terrain::Lava;
    if (contains(name, "crimson")) return Terrain::Crimson;
    if (contains(name, "warped")) return Terrain::Warped;
    if (contains(name, "basalt") || contains(name, "blackstone")) return Terrain::Basalt;
    if (contains(name, "end_stone")) return Terrain::EndStone;
    if (contains(name, "netherrack")) return Terrain::Netherrack;
    if (contains(name, "soul_")) return Terrain::SoulSand;
    if (contains(name, "deepslate")) return Terrain::DeepStone;
    if (contains(name, "brick") || contains(name, "concrete") || contains(name, "glass")) return Terrain::Masonry;
    if (contains(name, "ice")) return Terrain::Ice;
    if (contains(name, "mud")) return Terrain::Wetland;
    if (contains(name, "snow")) return Terrain::Snow;
    if (name == "sand" || name == "red_sand" || name == "gravel") return Terrain::Sand;
    if (contains(name, "grass") || name == "moss_block") return Terrain::Grass;
    if (contains(name, "dirt") || name == "farmland" || name == "podzol" || name == "mycelium") return Terrain::Soil;
    if (contains(name, "planks") || contains(name, "wood") || contains(name, "log") ||
        contains(name, "bamboo") || contains(name, "stem")) return Terrain::Wood;
    return Terrain::Rock;
}

uint32_t sceneryFlag(std::string_view name) {
    using namespace atlas;
    if (name.ends_with("_leaves") || name.ends_with("_log") || name.ends_with("_sapling")) {
        if (name.starts_with("cherry_")) return Cherry;
        if (name.starts_with("dark_oak_")) return DarkOak;
        if (name.starts_with("spruce_")) return Spruce;
        if (name.starts_with("jungle_")) return Jungle;
        if (name.starts_with("birch_")) return Birch;
        if (name.starts_with("mangrove_")) return Mangrove;
    }
    if (name == "pink_petals") return Cherry;
    if (name == "bamboo" || name == "bamboo_sapling") return Bamboo;
    if (name.ends_with("mangrove_roots") || name == "mangrove_propagule") return Mangrove;
    if (name == "cactus") return Cactus;
    if (name == "hardened_clay" || contains(name, "terracotta")) return Clay;
    if (name == "packed_ice" || name == "blue_ice") return BlueIce;
    if (contains(name, "coral") && !name.starts_with("dead_")) return Coral;
    if (name == "moss_block" || name == "moss_carpet" || name == "hanging_roots" ||
        name == "spore_blossom" || name.starts_with("cave_vines")) return Moss;
    if (name == "pointed_dripstone" || name == "dripstone_block") return Dripstone;
    if (name == "soul_fire") return SoulFire;
    if (name == "chorus_plant" || name == "chorus_flower") return Chorus;
    if (name == "flowing_water") return Flowing;
    if (name == "crimson_fungus" || name == "crimson_stem" || name == "crimson_nylium") return CrimsonGrowth;
    if (name == "warped_fungus" || name == "warped_stem" || name == "warped_nylium") return WarpedGrowth;
    constexpr std::string_view flowers[] = {"dandelion", "poppy", "allium", "azure_bluet", "oxeye_daisy",
        "lily_of_the_valley", "rose_bush", "lilac", "peony", "blue_orchid"};
    if (contains(name, "flower") || contains(name, "tulip") ||
        std::find(std::begin(flowers), std::end(flowers), name) != std::end(flowers)) return Flower;
    return 0;
}

Terrain material(std::string_view name, int32_t legacy, uint32_t& flags) {
    if (name == "air" || name == "cave_air" || name == "void_air") return Terrain::Unknown;
    flags |= sceneryFlag(name);
    if (contains(name, "leaves")) {
        flags |= atlas::Tree;
        return Terrain::Unknown;
    }
    if ((flags & atlas::Tree) && contains(name, "log")) return Terrain::Unknown;
    if (name == "snow_layer") {
        flags |= atlas::SnowTree;
        return Terrain::Unknown;
    }
    if (contains(name, "wheat") || contains(name, "potato") || contains(name, "carrot") || contains(name, "beetroot")) {
        flags |= atlas::Field;
        return Terrain::Unknown;
    }
    if (skipSurface(name, legacy)) {
        flags |= atlas::Shrub;
        return Terrain::Unknown;
    }
    if (name == "grass_path" || name == "dirt_path") flags |= atlas::Road;
    if (name == "farmland") flags |= atlas::Field;
    if (contains(name, "stairs") || contains(name, "planks") || contains(name, "brick")) flags |= atlas::Roof;
    if (flags & atlas::SnowTree) return Terrain::Snow;
    return ground(name);
}

Point spiral(int32_t index) {
    if (index == 0) return {0, 0};
    const int32_t root = static_cast<int32_t>(std::sqrt(index));
    const int32_t r = (root + 1) / 2;
    const int32_t side = 2 * r;
    const int32_t edgeIndex = index - (side - 1) * (side - 1);
    const int32_t along = edgeIndex % side - r;
    switch (edgeIndex / side) {
        case 0: return {r, along};
        case 1: return {-along, r};
        case 2: return {-r, -along};
        default: return {along, -r};
    }
}

atlas::Sky skyAt(const cJSON& clock, std::optional<float> temperature) {
    using atlas::Sky;
    constexpr float freezing = 0.15f;
    constexpr double horizon = 0.22;
    constexpr double dark = 0.8;
    const cJSON* rain = cJSON_GetObjectItemCaseSensitive(&clock, "raining");
    if (!rain) return Sky::Unknown;
    if (cJSON_IsTrue(rain)) {
        if (!temperature) return Sky::Unknown;
        if (*temperature < freezing) return Sky::Snow;
        return Sky::Rain;
    }
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(&clock, "thundering"))) return Sky::Unknown;
    const cJSON* sun = cJSON_GetObjectItemCaseSensitive(&clock, "solar");
    const double height = cJSON_GetObjectItemCaseSensitive(sun, "y")->valuedouble;
    if (std::abs(height) < horizon) {
        if (cJSON_GetObjectItemCaseSensitive(sun, "x")->valuedouble > 0) return Sky::Dawn;
        return Sky::Dusk;
    }
    if (cJSON_GetObjectItemCaseSensitive(sun, "nightFactor")->valuedouble > dark) return Sky::Stars;
    return Sky::Clear;
}

bool supportsFootprint(const void* block) {
    constexpr std::string_view vanilla = "minecraft:";
    const void* legacy = definition(block);
    std::string_view name = blockName(legacy);
    if (name.starts_with(vanilla)) name.remove_prefix(vanilla.size());
    if (name.find(':') != name.npos) return false;
    if (name == "grass") return blockLegacyId(legacy) == 2;
    constexpr std::string_view blocks[] = {
        "stone", "bedrock", "dirt", "coarse_dirt", "rooted_dirt", "grass_block", "podzol", "mycelium", "clay",
        "sand", "red_sand", "gravel", "cobblestone", "mossy_cobblestone", "deepslate", "cobbled_deepslate",
        "netherrack", "end_stone", "soul_soil", "basalt", "blackstone", "obsidian", "crying_obsidian", "snow",
        "snow_block", "tuff", "calcite", "granite", "diorite", "andesite", "polished_granite", "polished_diorite",
        "polished_andesite", "smooth_stone", "sandstone", "terracotta", "hardened_clay", "bricks", "brick_block",
        "moss_block", "planks", "crimson_stem", "warped_stem", "stripped_crimson_stem", "stripped_warped_stem",
        "mushroom_stem", "polished_deepslate"
    };
    constexpr std::string_view suffixes[] = {"_planks", "_log", "_wood", "_hyphae", "_ore", "_bricks",
        "_concrete", "_terracotta", "_wool", "_nylium", "_sandstone"};
    for (std::string_view suffix : suffixes) {
        if (name.ends_with(suffix)) return true;
    }
    return std::find(std::begin(blocks), std::end(blocks), name) != std::end(blocks);
}

bool underground(int32_t layer) {
    return layer != atlas::surface && layer != atlas::endIslands && layer != atlas::netherRoof;
}

int32_t band(int32_t y, const atlas::SurveyPlan& plan) {
    const int32_t base = plan.layer * atlas::bandHeight;
    if (underground(plan.layer) && y >= base - bandMargin && y < base + atlas::bandHeight + bandMargin)
        return plan.layer;
    return static_cast<int32_t>(std::floor(double(y) / atlas::bandHeight));
}

}

bool PlayerEnvironment::naturalRoof(const BlockSource& source, BlockPos feet) const {
    feet.y += headroom;
    if (feet.y >= source.maximum) return false;
    const BlockView head = readBlock(source, feet);
    if (head.error) throw Error(head.error, "无法读取图志所在层");
    const BlockReader read = reinterpret_cast<BlockReader>(getBlock);
    const int32_t start = feet.y;
    for (; feet.y < source.maximum; ++feet.y) {
        const void* block = head.block;
        if (feet.y != start) block = read(source.source, &feet);
        const void* legacy = definition(block);
        const std::string_view name = localName(blockName(legacy));
        const int32_t id = blockLegacyId(legacy);
        if (isNatural(name, id)) return true;
        if (!skipSurface(name, id) && !contains(name, "leaves")) return false;
    }
    return false;
}

bool PlayerEnvironment::surveyPart(const BlockSource& source, BlockPos point, int32_t layer,
    atlas::Detail& part, atlas::Tile& tile) const {
    const int32_t topY = source.maximum - 1;
    const BlockView top = readBlock(source, {point.x, topY, point.z});
    if (top.error) {
        if (std::string_view(top.error) == "chunk_unloaded") return false;
        throw Error(top.error, "探险区域无法读取");
    }
    const bool cave = underground(layer);
    const int32_t base = layer * atlas::bandHeight;
    int32_t bottom = source.minimum;
    point.y = scanUpperBound(source, top.block);
    if (point.y > topY) throw Error("atlas_sections", "图志分节高度异常");
    if (cave) {
        point.y = std::min(point.y, base + atlas::bandHeight + bandMargin);
        bottom = std::max(bottom, base - bandMargin - 1);
    }

    const BlockReader read = reinterpret_cast<BlockReader>(getBlock);
    int32_t space = 0;
    uint32_t flags = 0;
    bool solid = false;
    for (; point.y >= bottom; --point.y) {
        const void* block = top.block;
        if (point.y != topY) block = read(source.source, &point);
        const void* legacy = definition(block);
        const std::string_view name = localName(blockName(legacy));
        if (name.empty()) throw Error("atlas_block", "图志方块名称为空");
        const Terrain kind = material(name, blockLegacyId(legacy), flags);
        if (kind == Terrain::Unknown) {
            ++space;
            continue;
        }
        solid = true;
        if (cave && space < headroom) {
            space = 0;
            continue;
        }
        part = {point.y, kind};
        tile.flags |= flags;
        return true;
    }
    if (cave && solid) part = {base, Terrain::CaveWall};
    else if (layer == atlas::endIslands) part = {source.minimum, Terrain::Void};
    else return false;
    return true;
}

void PlayerEnvironment::surveyCell(const BlockSource& source, Point key, atlas::Survey& out) const {
    constexpr Point samples[] = {{1, 1}, {3, 1}, {1, 3}, {3, 3}};
    atlas::Quarters details{};
    atlas::Tile tile;
    std::array<int, static_cast<size_t>(Terrain::Ice) + 1> counts{};
    int most = 0;
    for (size_t i = 0; i < details.size(); ++i) {
        const int32_t x = key.x * atlas::cellWidth + samples[i].x;
        const int32_t z = key.z * atlas::cellWidth + samples[i].z;
        if (std::abs(x) > atlas::worldLimit || std::abs(z) > atlas::worldLimit) return;
        atlas::Detail& detail = details[i];
        if (!surveyPart(source, {x, 0, z}, out.layer, detail, tile)) return;
        int& count = counts[static_cast<size_t>(detail.material)];
        ++count;
        if (count > most) {
            tile.material = detail.material;
            tile.y = detail.y;
            most = count;
        }
    }
    out.cells.push_back({key, tile, details});
}

void PlayerEnvironment::survey(void* player, void* client, const atlas::SurveyPlan& plan, atlas::Survey& out) const {
    const Location pose = locate(player);
    const float* angles = reinterpret_cast<const float*(*)(void*)>(rotation)(player);
    if (!angles || !std::isfinite(angles[1])) throw Error("atlas_orientation", "玩家朝向不可用");
    void* dim = reinterpret_cast<void*(*)(void*)>(dimension)(player);
    const BlockSource source = openBlocks(client, dim);
    if (source.error) throw Error(source.error, "探险图志维度不可用");
    out.minY = source.minimum;
    out.maxY = source.maximum - 1;
    out.x = pose.point.x;
    out.y = pose.shape.lower.y;
    out.z = pose.point.z;
    out.yaw = angles[1];
    if (ready(Kind::Clock)) {
        Json clock = object();
        appendClock(clock.get(), dim);
        const cJSON* time = cJSON_GetObjectItemCaseSensitive(clock.get(), "timeOfDay");
        if (time) out.night = time->valueint >= nightStart && time->valueint < nightEnd;
        if (out.viewing && out.dimension == 0) {
            std::optional<float> temperature;
            if (ready(Kind::Climate) && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(clock.get(), "raining")))
                temperature = temperatureAt(source, pose.feet);
            out.sky = skyAt(*clock, temperature);
        }
    }
    if (out.dimension == 2) out.layer = atlas::endIslands;
    else if (out.dimension == 1 && pose.feet.y >= source.maximum) out.layer = atlas::netherRoof;
    else if (out.dimension == 1 || naturalRoof(source, pose.feet)) out.layer = band(pose.feet.y, plan);
    else out.layer = atlas::surface;

    constexpr double stepTolerance = 0.05;
    const int32_t floorY = static_cast<int32_t>(std::round(out.y));
    if (out.dimension == 0 && underground(out.layer) && floorY > source.minimum &&
        std::abs(out.y - floorY) <= stepTolerance && hasActorComponent(player, abi::PlayerEnvironment_groundHash)) {
        const BlockView support = readBlock(source, {pose.feet.x, floorY - 1, pose.feet.z});
        if (support.error) throw Error(support.error, "无法读取图志落脚点");
        if (supportsFootprint(support.block)) out.footprint = floorY - 1;
    }
    const int32_t cx = static_cast<int32_t>(std::floor(out.x / atlas::cellWidth));
    const int32_t cz = static_cast<int32_t>(std::floor(out.z / atlas::cellWidth));
    if (out.session == plan.session && out.layer == plan.layer &&
        std::abs(cx - plan.center.x) <= walkingRadius && std::abs(cz - plan.center.z) <= walkingRadius) {
        out.cursor = plan.cursor;
        out.center = plan.center;
    } else out.center = {cx, cz};
    int32_t radius = surfaceRadius;
    if (underground(out.layer)) radius = nearRadius;
    const int32_t diameter = 2 * radius + 1;
    const int32_t count = diameter * diameter;
    out.sampledAt = std::chrono::steady_clock::now();
    const std::chrono::steady_clock::time_point end = out.sampledAt + tickBudget;
    for (int32_t n = 0; n < maximumCells; ++n) {
        const Point delta = spiral(out.cursor);
        surveyCell(source, {out.center.x + delta.x, out.center.z + delta.z}, out);
        ++out.cursor;
        if (out.cursor == count) out.cursor = 0;
        if (std::chrono::steady_clock::now() >= end) break;
    }
}

Json Startup::atlasWorldMarkers(std::string& output) {
    // Bypass atlasCommands/journalMutex and serialize binary directly so 60-120Hz VSYNC never builds JSON.
    output.clear();
    const uint64_t worldRev = worlds.revision();
    const atlas::Journal::WorldMarkers snap = journal.worldMarkerSnapshot(worldRev);
    const std::optional<CameraSnapshot::View> cam = camera.presentedView(worldRev);
    const bool ready = snap.ready && snap.hudVisible && cam.has_value();
    const auto appendPod = [&](auto value) {
        static_assert(std::is_trivially_copyable_v<decltype(value)>);
        output.append(reinterpret_cast<const char*>(&value), sizeof(value));
    };
    const auto appendStr = [&](const std::string& text) {
        const uint16_t len = static_cast<uint16_t>(std::min<size_t>(text.size(), UINT16_MAX));
        appendPod(len);
        output.append(text.data(), len);
    };
    output.reserve(5 + (ready ? snap.markers.size() * 64 : 0));
    appendPod(static_cast<uint8_t>(ready ? 1u : 0u));
    appendPod(uint32_t{0u});
    if (!ready) return object();

    constexpr double markerVerticalLift = 1.5;
    constexpr double minClipW = 0.05;
    constexpr double offscreenMargin = 0.15;
    // Smoothly transition gaze from 0 at 14 deg off-center to 1 within 6.5 deg of crosshair.
    constexpr double gazeOuterCos = 0.9702957262759965;
    constexpr double gazeInnerCos = 0.9935718550666723;
    const auto& m = cam->matrix;
    uint32_t count = 0;
    for (const atlas::Marker& marker : snap.markers) {
        const double rx = (marker.x + 0.5) - static_cast<double>(cam->eye[0]);
        const double ry = (marker.y + markerVerticalLift) - static_cast<double>(cam->eye[1]);
        const double rz = (marker.z + 0.5) - static_cast<double>(cam->eye[2]);
        const double cx = m[0] * rx + m[4] * ry + m[8] * rz + m[12];
        const double cy = m[1] * rx + m[5] * ry + m[9] * rz + m[13];
        const double cw = m[3] * rx + m[7] * ry + m[11] * rz + m[15];
        if (!std::isfinite(cw) || cw <= minClipW) continue;
        const double sx = (cx / cw + 1.0) * 0.5;
        const double sy = (1.0 - cy / cw) * 0.5;
        if (sx < -offscreenMargin || sx > 1.0 + offscreenMargin ||
            sy < -offscreenMargin || sy > 1.0 + offscreenMargin) continue;
        const double dist = std::hypot(rx, ry, rz);
        const double dot = dist > 1e-4
            ? (rx * cam->forward[0] + ry * cam->forward[1] + rz * cam->forward[2]) / dist
            : 1.0;
        double gaze = (dot - gazeOuterCos) / (gazeInnerCos - gazeOuterCos);
        if (gaze < 0.0) gaze = 0.0;
        else if (gaze > 1.0) gaze = 1.0;
        appendPod(static_cast<int32_t>(marker.x));
        appendPod(static_cast<int32_t>(marker.y));
        appendPod(static_cast<int32_t>(marker.z));
        appendPod(static_cast<float>(dist));
        appendPod(static_cast<float>(sx));
        appendPod(static_cast<float>(sy));
        appendPod(static_cast<float>(gaze));
        appendStr(marker.id);
        appendStr(marker.name);
        appendStr(marker.icon);
        ++count;
    }
    std::memcpy(output.data() + 1, &count, sizeof(count));
    return object();
}

Json Startup::atlasAction(const std::string& action, const cJSON& request) {
    std::lock_guard command(atlasCommands);
    const bool record = action == "record";
    const bool viewing = record && cJSON_HasObjectItem(&request, "reach");
    if (record) {
        try {
            recordAtlas(viewing);
        } catch (const Error& error) {
            if (error.code == "game_world_changed") {
                atlasMaps.listen(0);
                std::lock_guard lock(journalMutex);
                journal.leave();
            } else if (error.code != "chunk_unloaded") throw;
        }
        std::lock_guard lock(journalMutex);
        if (viewing) return journal.page(request, worlds.revision());
        return journal.status(worlds.revision());
    }
    std::lock_guard lock(journalMutex);
    if (action == "pick") return journal.pick(request, worlds.revision());
    if (action == "disable" || (action == "toggle" && journal.isEnabled())) {
        atlasMaps.listen(0);
        journal.enable(false);
    } else if (action == "enable" || action == "toggle") {
        std::lock_guard startupLock(operation);
        if (!worlds.identityReady() || !updateError.empty())
            throw Error("atlas_unavailable", "图志正在等待游戏世界初始化");
        for (PlayerEnvironment::Kind kind : {PlayerEnvironment::Kind::Spatial, PlayerEnvironment::Kind::Blocks,
                PlayerEnvironment::Kind::Rotation, PlayerEnvironment::Kind::Surface}) {
            if (!playerEnvironment.ready(kind)) throw Error("atlas_unavailable", "当前游戏版本无法记录探险图志");
        }
        journal.enable(true);
    } else if (action == "pause" || action == "flush") {
        if (action == "pause") atlasMaps.listen(0);
        journal.flush();
    } else if (action == "icons" || action == "addIcon") {
        if (action == "icons") return journal.icons();
        return journal.addIcon(request);
    } else if (action == "add" || action == "update" || action == "delete") {
        journal.edit(action, request, worlds.revision());
    } else throw Error("unsupported_operation", "未知图志操作");
    return journal.status(worlds.revision());
}

Json Startup::atlasRender(const cJSON& request, std::string& output) {
    std::lock_guard command(atlasCommands);
    const cJSON* surveyField = cJSON_GetObjectItemCaseSensitive(&request, "survey");
    const bool shouldSurvey = !surveyField || cJSON_IsTrue(surveyField);
    const cJSON* viewingField = cJSON_GetObjectItemCaseSensitive(&request, "viewing");
    const bool viewing = viewingField && cJSON_IsTrue(viewingField);
    if (shouldSurvey) {
        try {
            recordAtlas(viewing);
        } catch (const Error& error) {
            if (error.code == "game_world_changed") {
                atlasMaps.listen(0);
                std::lock_guard lock(journalMutex);
                journal.leave();
            } else if (error.code != "chunk_unloaded") throw;
        }
    }
    std::lock_guard lock(journalMutex);
    return journal.renderRaster(request, worlds.revision(), output);
}

}
