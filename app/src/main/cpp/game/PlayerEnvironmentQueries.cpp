#include "PlayerEnvironment.h"
#include "BlockData.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>

namespace infinite::game {
namespace {
constexpr std::chrono::milliseconds worldBlockBatchBudget{1};

bool near(int32_t point, int32_t origin) {
    return std::abs(int64_t(point) - origin) <= 32;
}

struct StandingTerrain {
    const char* name = nullptr;
    bool support = false;
    bool clearance = false;
    bool plainAir = false;
};

StandingTerrain standingTerrain(std::string_view name, int legacyId) {
    if (name.starts_with("minecraft:")) name.remove_prefix(10);
    if (name.find(':') != name.npos) return {};
    for (const auto marker : {"unknown", "placeholder", "reserved", "client_request", "invisible_bedrock"})
        if (name.find(marker) != name.npos) return {};
    const auto is = [&](std::initializer_list<std::string_view> names) {
        return std::find(names.begin(), names.end(), name) != names.end();
    };
    if (is({"air", "cave_air", "void_air"})) return {"air", false, true, true};
    if (is({"water", "flowing_water"})) return {"water"};
    if (name == "ladder") return {"ladder"};
    if (is({"lava", "flowing_lava", "fire", "soul_fire", "magma", "magma_block", "cactus", "sweet_berry_bush",
        "powder_snow", "campfire", "soul_campfire", "wither_rose"})) return {"hazard"};
    if ((name == "grass" && legacyId == 31) || is({"short_grass", "tall_grass", "tallgrass", "fern", "large_fern",
        "short_dry_grass", "tall_dry_grass", "dead_bush", "deadbush", "dandelion", "yellow_flower", "red_flower",
        "poppy", "blue_orchid", "allium", "azure_bluet", "oxeye_daisy", "cornflower", "lily_of_the_valley",
        "sunflower", "lilac", "rose_bush", "peony", "red_tulip", "orange_tulip", "white_tulip", "pink_tulip",
        "double_plant", "pink_petals", "wildflowers", "leaf_litter", "bush", "vine", "weeping_vines", "twisting_vines",
        "cave_vines", "cave_vines_body", "cave_vines_head", "seagrass", "tall_seagrass", "kelp", "kelp_plant",
        "glow_lichen", "hanging_roots", "nether_sprouts", "warped_roots", "crimson_roots", "spore_blossom",
        "brown_mushroom", "red_mushroom"})) return {"air", false, true};
    bool support = (name == "grass" && legacyId == 2) || is({"stone", "bedrock", "dirt", "coarse_dirt", "rooted_dirt",
        "grass_block", "podzol", "mycelium", "clay", "sand", "red_sand", "gravel", "cobblestone", "mossy_cobblestone",
        "deepslate", "cobbled_deepslate", "netherrack", "end_stone", "soul_soil", "basalt", "blackstone", "obsidian",
        "crying_obsidian", "snow", "snow_block", "tuff", "calcite", "granite", "diorite", "andesite", "polished_granite",
        "polished_diorite", "polished_andesite", "smooth_stone", "sandstone", "terracotta", "hardened_clay", "bricks",
        "brick_block", "moss_block", "planks", "crimson_stem", "warped_stem", "stripped_crimson_stem",
        "stripped_warped_stem", "mushroom_stem", "polished_deepslate"});
    for (const auto suffix : {"_planks", "_log", "_wood", "_hyphae", "_ore", "_bricks", "_concrete", "_terracotta",
        "_wool", "_nylium", "_sandstone"}) support = support || name.ends_with(suffix);
    if (support) return {"solid", true};
    if (name.ends_with("_leaves") || is({"mud", "soul_sand", "ice", "packed_ice", "blue_ice"})) return {"solid"};
    return {};
}

}

Json PlayerEnvironment::standingColumns(void* player, void* client, const std::vector<BlockPos>& points,
    bool absolute) const {
    const auto feet = locate(player).feet;
    const auto source = openBlocks(client, reinterpret_cast<void*(*)(void*)>(dimension)(player));
    auto result = object();
    auto* origin = cJSON_AddObjectToObject(result.get(), "feetBlock");
    cJSON_AddNumberToObject(origin, "x", feet.x);
    cJSON_AddNumberToObject(origin, "y", feet.y);
    cJSON_AddNumberToObject(origin, "z", feet.z);
    auto* columns = cJSON_AddArrayToObject(result.get(), "columns");
    struct Seen { int64_t x, y, z; const cJSON* row; };
    std::vector<Seen> seen;
    for (const auto point : points) {
        const int64_t x = int64_t(point.x) + (absolute ? 0 : feet.x);
        const int64_t y = int64_t(point.y) + (absolute ? 0 : feet.y);
        const int64_t z = int64_t(point.z) + (absolute ? 0 : feet.z);
        const auto previous = std::find_if(seen.begin(), seen.end(), [&](const Seen& item) {
            return item.x == x && item.y == y && item.z == z;
        });
        if (previous != seen.end()) {
            cJSON_AddItemToArray(columns, cJSON_Duplicate(previous->row, true));
            continue;
        }
        std::array<StandingTerrain, 5> cells{};
        if (std::abs(x) <= 30'000'000 && std::abs(z) <= 30'000'000 && std::abs(y) <= 4096 &&
            near(static_cast<int32_t>(x), feet.x) && near(static_cast<int32_t>(y), feet.y) && near(static_cast<int32_t>(z), feet.z)) {
            for (int offset = -2; offset <= 2; ++offset) {
                const BlockPos target{static_cast<int32_t>(x), static_cast<int32_t>(y) + offset, static_cast<int32_t>(z)};
                const auto view = readBlock(source, target);
                if (view.error) continue;
                const auto block = describeBlock(view.block, target);
                cells[offset + 2] = standingTerrain(stringField(block.get(), "id"),
                    cJSON_GetObjectItemCaseSensitive(block.get(), "legacyId")->valueint);
            }
        }
        auto* row = cJSON_CreateObject();
        cJSON_AddNumberToObject(row, "x", x);
        cJSON_AddNumberToObject(row, "y", y);
        cJSON_AddNumberToObject(row, "z", z);
        auto* levels = cJSON_AddArrayToObject(row, "levels");
        for (size_t index = 1; index <= 3; ++index) {
            const auto support = cells[index - 1], body = cells[index], head = cells[index + 1];
            const char* state = "unknown";
            if (support.name && body.name && head.name) {
                state = "blocked";
                if (support.support && body.clearance && head.clearance) state = "stand";
                else if (std::string_view(body.name) == "water" && head.plainAir &&
                    (support.support || std::string_view(support.name) == "water")) state = "surfaceWater";
            }
            auto* level = cJSON_CreateObject();
            cJSON_AddNumberToObject(level, "y", y + int(index) - 2);
            setString(level, "state", state);
            const auto add = [&](const char* key, const char* name) {
                if (name) cJSON_AddStringToObject(level, key, name);
                else cJSON_AddNullToObject(level, key);
            };
            add("support", support.name);
            add("feet", body.name);
            add("head", head.name);
            cJSON_AddItemToArray(levels, level);
        }
        seen.push_back({x, y, z, row});
        cJSON_AddItemToArray(columns, row);
    }
    return result;
}

Json PlayerEnvironment::regionBlocks(void* player, void* client, BlockPos minimum, BlockPos maximum,
    int offset, int limit) const {
    const auto feet = locate(player).feet;
    const auto source = openBlocks(client, reinterpret_cast<void*(*)(void*)>(dimension)(player));
    const auto width = maximum.x - minimum.x + 1, depth = maximum.z - minimum.z + 1;
    const auto layer = width * depth, volume = layer * (maximum.y - minimum.y + 1);
    const auto end = std::min(volume, offset + limit);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
    auto result = object();
    auto* indices = cJSON_AddArrayToObject(result.get(), "indices");
    auto* palette = cJSON_AddArrayToObject(result.get(), "palette");
    int visited = 0, missing = 0;
    for (int index = offset; index < end && (!visited || std::chrono::steady_clock::now() < deadline); ++index) {
        const BlockPos target{minimum.x + index % width, minimum.y + index / layer, minimum.z + (index / width) % depth};
        int code = -1;
        if (near(target.x, feet.x) && near(target.z, feet.z)) {
            const auto view = readBlock(source, target);
            if (!view.error) {
                auto block = describeBlock(view.block, target);
                for (const auto* key : {"x", "y", "z"}) cJSON_DeleteItemFromObjectCaseSensitive(block.get(), key);
                code = 0;
                const cJSON* row;
                cJSON_ArrayForEach(row, palette) {
                    if (cJSON_Compare(row, block.get(), true)) break;
                    ++code;
                }
                if (!row) cJSON_AddItemToArray(palette, block.release());
            }
        }
        missing += code < 0;
        cJSON_AddItemToArray(indices, cJSON_CreateNumber(code));
        ++visited;
    }
    cJSON_AddNumberToObject(result.get(), "offset", offset);
    cJSON_AddNumberToObject(result.get(), "total", volume);
    cJSON_AddNumberToObject(result.get(), "unavailable", missing);
    if (offset + visited < volume) cJSON_AddNumberToObject(result.get(), "nextOffset", offset + visited);
    else cJSON_AddNullToObject(result.get(), "nextOffset");
    return result;
}

int PlayerEnvironment::scanUpperBound(const BlockSource& source, const void* topBlock) const {
    const auto* chunk = field<const void*>(source.source, abi::PlayerEnvironment_sourceChunk);
    const auto* begin = field<const unsigned char*>(chunk, abi::Surface_sectionsBegin);
    const auto* end = field<const unsigned char*>(chunk, abi::Surface_sectionsEnd);
    int sections = begin == end ? 0 : int((end - begin) / abi::Surface_sectionStride);
    const auto* legacy = field<const void*>(topBlock, abi::PlayerEnvironment_blockLegacy);
    const auto name = stringView(static_cast<const unsigned char*>(legacy) + abi::PlayerEnvironment_blockName);
    if (field<uint16_t>(legacy, abi::PlayerEnvironment_blockId) == 0 && (name == "minecraft:air" || name == "air")) {
        const auto air = [&](const void* palette) {
            return palette && field<uintptr_t>(palette, 0) == uniformPaletteTable &&
                field<const void*>(palette, abi::Surface_uniformBlock) == topBlock;
        };
        while (sections) {
            const auto* section = begin + (sections - 1) * abi::Surface_sectionStride;
            const auto* primary = field<const void*>(section, abi::Surface_primaryPalette);
            const auto* extra = field<const void*>(section, abi::Surface_extraPalette);
            if (!air(primary) || (extra && !air(extra))) break;
            --sections;
        }
    }
    return source.minimum + sections * 16 - 1;
}

Json PlayerEnvironment::columns(void* player, void* client, const std::vector<BlockPos>& points,
    bool surface, bool absolute) const {
    const auto feet = locate(player).feet;
    const auto source = openBlocks(client, reinterpret_cast<void*(*)(void*)>(dimension)(player));
    Json result = object();
    cJSON* origin = cJSON_AddObjectToObject(result.get(), "origin");
    cJSON_AddNumberToObject(origin, "x", feet.x);
    cJSON_AddNumberToObject(origin, "z", feet.z);
    cJSON* columns = cJSON_AddArrayToObject(result.get(), "columns");
    struct Seen { BlockPos target; const cJSON* row; };
    std::vector<Seen> seen;
    size_t reads = 0;
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
    const auto scanSurfaceRow = [&](cJSON* row, const BlockPos& target, bool loaded, int upper) {
        if (!loaded || target.y < source.minimum) {
            setString(row, "state", "unavailable");
            return;
        }
        int cursor = std::min(target.y, upper);
        const char* state = cursor < source.minimum ? "empty" : "pending";
        while (cursor >= source.minimum && reads < 64 && (reads == 0 || std::chrono::steady_clock::now() < deadline)) {
            const BlockView view = readBlock(source, {target.x, cursor, target.z});
            ++reads;
            if (view.error) { state = "unavailable"; break; }
            const void* legacy = field<const void*>(view.block, abi::PlayerEnvironment_blockLegacy);
            if (!skipSurface(blockName(legacy), blockLegacyId(legacy))) {
                Json block = describeBlock(view.block, {target.x, cursor, target.z});
                cJSON_DeleteItemFromObjectCaseSensitive(block.get(), "x");
                cJSON_DeleteItemFromObjectCaseSensitive(block.get(), "z");
                cJSON_AddItemToObject(row, "surface", block.release());
                state = "surface";
                break;
            }
            if (--cursor < source.minimum) { state = "empty"; break; }
        }
        setString(row, "state", state);
        if (std::string_view(state) == "pending") cJSON_AddNumberToObject(row, "nextY", cursor);
    };
    for (const BlockPos& point : points) {
        const BlockPos target{absolute ? point.x : feet.x + point.x, point.y, absolute ? point.z : feet.z + point.z};
        const auto same = std::find_if(seen.begin(), seen.end(), [&](const Seen& item) {
            return item.target.x == target.x && item.target.y == target.y && item.target.z == target.z;
        });
        if (same != seen.end()) {
            cJSON_AddItemToArray(columns, cJSON_Duplicate(same->row, true));
            continue;
        }
        Json row = object();
        cJSON_AddNumberToObject(row.get(), "x", target.x);
        cJSON_AddNumberToObject(row.get(), "z", target.z);
        BlockView top{nullptr, 0, 0, "block_out_of_range"};
        if (std::abs(int64_t(target.x)) <= 30'000'000 && std::abs(int64_t(target.z)) <= 30'000'000 &&
            near(target.x, feet.x) && near(target.z, feet.z))
            top = readBlock(source, {target.x, source.maximum - 1, target.z});
        const bool loaded = !top.error;
        const int upper = loaded ? scanUpperBound(source, top.block) : source.minimum - 1;
        if (surface) {
            scanSurfaceRow(row.get(), target, loaded, upper);
        } else if (loaded) {
            cJSON_AddNumberToObject(row.get(), "minY", source.minimum);
            cJSON_AddNumberToObject(row.get(), "maxYExclusive", source.maximum);
            cJSON_AddNumberToObject(row.get(), "scanUpperY", upper);
        } else {
            row.reset(cJSON_CreateNull());
        }
        seen.push_back({target, row.get()});
        cJSON_AddItemToArray(columns, row.release());
    }
    return result;
}

Json PlayerEnvironment::blockState(void* player, void* client, BlockPos offset, size_t property,
    const BlockStates& states) const {
    const auto feet = locate(player).feet;
    const BlockPos target{coordinate(double(feet.x) + offset.x), coordinate(double(feet.y) + offset.y),
        coordinate(double(feet.z) + offset.z)};
    const auto source = openBlocks(client, reinterpret_cast<void*(*)(void*)>(dimension)(player));
    const auto view = readBlock(source, target);
    const auto value = view.error ? std::nullopt : states.read(view.block, property);
    auto result = object();
    cJSON_AddNumberToObject(result.get(), "x", target.x);
    cJSON_AddNumberToObject(result.get(), "y", target.y);
    cJSON_AddNumberToObject(result.get(), "z", target.z);
    cJSON_AddNumberToObject(result.get(), "property", property);
    if (!value) {
        cJSON_AddNullToObject(result.get(), "value");
        setString(result.get(), "error", view.error ? "block_unavailable" : "block_property_unavailable");
    } else if (BlockStates::boolean(property)) cJSON_AddBoolToObject(result.get(), "value", *value != 0);
    else cJSON_AddNumberToObject(result.get(), "value", *value);
    return result;
}

Json PlayerEnvironment::blockBatch(void* player, void* client, const std::vector<BlockPos>& points,
    uint32_t fields, bool absolute, const BlockStates& states, const BlockEntities& entities) const {
    const auto feet = locate(player).feet;
    auto* currentDimension = reinterpret_cast<void*(*)(void*)>(dimension)(player);
    const auto source = openBlocks(client, currentDimension);
    auto result = object();
    appendPosition(result.get(), "feetBlock", feet.x, feet.y, feet.z);
    auto* cells = cJSON_AddArrayToObject(result.get(), "blocks");
    const auto near = [](int32_t value, int32_t origin) { return std::abs(int64_t(value) - origin) <= 32; };
    for (const auto point : points) {
        const BlockPos target = absolute ? point : BlockPos{coordinate(double(feet.x) + point.x),
            coordinate(double(feet.y) + point.y), coordinate(double(feet.z) + point.z)};
        if (absolute && (!near(target.x, feet.x) || !near(target.y, feet.y) || !near(target.z, feet.z))) {
            cJSON_AddItemToArray(cells, cJSON_CreateNull());
            continue;
        }
        const auto view = readBlock(source, target);
        if (view.error) {
            cJSON_AddItemToArray(cells, cJSON_CreateNull());
            continue;
        }
        auto cell = describeBlock(view.block, target);
        if (fields & 0x3fff) {
            auto* values = cJSON_AddObjectToObject(cell.get(), "states");
            for (size_t property = 0; property < BlockStates::count; ++property) {
                if (!(fields & (1U << property))) continue;
                const auto value = states.read(view.block, property);
                const auto* name = BlockStates::name(property);
                if (!value) cJSON_AddNullToObject(values, name);
                else if (BlockStates::boolean(property)) cJSON_AddBoolToObject(values, name, *value != 0);
                else cJSON_AddNumberToObject(values, name, *value);
            }
        }
        if (fields & 0x4000) appendClimate(cell.get(), source, target);
        if (fields & 0x8000) entities.append(cell.get(), source.source, target.x, target.y, target.z, false);
        if (fields & 0x10000) {
            const auto hardness = field<float>(view.block, abi::Block_hardness);
            if (std::isfinite(hardness)) cJSON_AddNumberToObject(cell.get(), "hardness", hardness);
            else cJSON_AddNullToObject(cell.get(), "hardness");
        }
        cJSON_AddItemToArray(cells, cell.release());
    }
    return result;
}

Json PlayerEnvironment::worldBlockBatch(void* player, void* client, const std::vector<BlockPos>& points,
    const BlockStates& states, const BlockEntities& entities) const {
    void* currentDimension = reinterpret_cast<void*(*)(void*)>(dimension)(player);
    const BlockSource source = openBlocks(client, currentDimension);
    Json result = object();
    cJSON* cells = cJSON_AddArrayToObject(result.get(), "blocks");
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + worldBlockBatchBudget;
    size_t visited = 0;
    for (size_t index = 0; index < points.size(); ++index) {
        if (visited && std::chrono::steady_clock::now() >= deadline) break;
        const BlockPos point = points[index];
        const BlockView view = readBlock(source, point);
        if (view.error) {
            cJSON_AddItemToArray(cells, cJSON_CreateNull());
            ++visited;
            continue;
        }
        const void* legacy = field<const void*>(view.block, abi::PlayerEnvironment_blockLegacy);
        const std::string identifier = blockIdentifier(legacy);
        Json cell = object();
        blockFields(*cell, point, view.block, identifier);
        cJSON_AddNumberToObject(cell.get(), "legacyId", blockLegacyId(legacy));
        if (identifier == "minecraft:air" || identifier == "minecraft:cave_air" || identifier == "minecraft:void_air") {
            cJSON_AddObjectToObject(cell.get(), "states");
            cJSON_AddNullToObject(cell.get(), "blockEntity");
            cJSON_AddItemToArray(cells, cell.release());
            ++visited;
            continue;
        }
        cJSON* values = cJSON_AddObjectToObject(cell.get(), "states");
        for (size_t property = 0; property < BlockStates::count; ++property) {
            const std::optional<int32_t> value = states.read(view.block, property);
            const char* name = BlockStates::name(property);
            if (!value) cJSON_AddNullToObject(values, name);
            else if (BlockStates::boolean(property)) cJSON_AddBoolToObject(values, name, *value != 0);
            else cJSON_AddNumberToObject(values, name, *value);
        }
        entities.append(cell.get(), source.source, point.x, point.y, point.z, true);
        cJSON_AddItemToArray(cells, cell.release());
        ++visited;
    }
    cJSON_AddNumberToObject(result.get(), "visited", static_cast<double>(visited));
    return result;
}

Json PlayerEnvironment::blockRay(void* player, void* client, const std::array<double, 6>& coordinates) const {
    auto result = parse(R"({"state":"unavailable","hit":null,"liquidHit":null})");
    const Vec3 from{float(coordinates[0]), float(coordinates[1]), float(coordinates[2])};
    const Vec3 to{float(coordinates[3]), float(coordinates[4]), float(coordinates[5])};
    const auto distance = [](Vec3 a, Vec3 b) {
        return std::hypot(double(a.x) - b.x, double(a.y) - b.y, double(a.z) - b.z);
    };
    const auto length = distance(from, to);
    const auto origin = locate(player).point;
    if (length == 0 || length > 16 || distance(origin, from) > 24 || distance(origin, to) > 24) return result;
    const auto source = openBlocks(client, reinterpret_cast<void*(*)(void*)>(dimension)(player));
    if (source.error || field<uintptr_t>(source.source, 0) != sourceTable) return result;
    if (std::min(from.y, to.y) < source.minimum || std::max(from.y, to.y) >= source.maximum) return result;
    for (auto x = chunk(coordinate(std::min(from.x, to.x))); x <= chunk(coordinate(std::max(from.x, to.x))); ++x)
        for (auto z = chunk(coordinate(std::min(from.z, to.z))); z <= chunk(coordinate(std::max(from.z, to.z))); ++z)
            if (readBlock(source, {x * 16, source.maximum - 1, z * 16}).error) return result;
    const std::optional<RayResult> ray = clipBlocks(source, from, to);
    if (!ray) return result;
    const auto append = [&](const char* key, const RayIntersection& intersection) {
        Json value = object();
        const Vec3& point = intersection.point;
        const BlockPos& cell = intersection.cell;
        appendPosition(value.get(), "point", point.x, point.y, point.z);
        appendPosition(value.get(), "block", cell.x, cell.y, cell.z);
        cJSON_AddNumberToObject(value.get(), "face", intersection.face);
        cJSON_ReplaceItemInObjectCaseSensitive(result.get(), key, value.release());
    };
    if (ray->block) append("hit", *ray->block);
    if (ray->liquid) append("liquidHit", *ray->liquid);
    cJSON_SetValuestring(cJSON_GetObjectItemCaseSensitive(result.get(), "state"), ray->block ? "block" : "clear");
    return result;
}

std::optional<PlayerEnvironment::RayResult> PlayerEnvironment::clipBlocks(const BlockSource& source, Vec3 from, Vec3 to) const {
    const auto* filter = field<const void*>(reinterpret_cast<const void*>(rayFilter), 0);
    constexpr size_t filterCallableOffset = 0x20;
    if (!filter || !field<uintptr_t>(filter, filterCallableOffset)) return std::nullopt;

    // A nontrivial carrier preserves ARM64 X8 return placement for the engine HitResult.
    struct NativeHit {
        alignas(8) std::array<unsigned char, abi::Trajectory_hitResultBytes> bytes{};
        ~NativeHit() noexcept {}
    };
    static_assert(sizeof(NativeHit) == 0x88 && alignof(NativeHit) == 8);
    using Clip = NativeHit(*)(void*, const Vec3*, const Vec3*, bool, int, int, bool, bool,
        const void*, const void*, bool, bool);
    const auto hit = reinterpret_cast<Clip>(clip)(source.source, &from, &to, true, 2, 32, false, false, nullptr, filter, false, false);
    const std::unique_ptr<void, void(*)(void*)> owner(field<void*>(hit.bytes.data(), abi::Trajectory_hitOwnerOffset),
        reinterpret_cast<void(*)(void*)>(releaseHit));
    enum class NativeType : int32_t { Block = 0, Miss = 3 };
    const NativeType type = field<NativeType>(hit.bytes.data(), abi::Trajectory_hitTypeOffset);
    if (type != NativeType::Block && type != NativeType::Miss) return std::nullopt;
    const auto distance = [](Vec3 a, Vec3 b) {
        return std::hypot(double(a.x) - b.x, double(a.y) - b.y, double(a.z) - b.z);
    };
    const double length = distance(from, to);
    const auto intersection = [&](size_t pointOffset, size_t blockOffset, size_t faceOffset) -> std::optional<RayIntersection> {
        const Vec3 point = field<Vec3>(hit.bytes.data(), pointOffset);
        const uint8_t face = field<uint8_t>(hit.bytes.data(), faceOffset);
        if (!finite(point) || face > 5 || distance(point, from) > length * 1.05) return std::nullopt;
        const BlockPos cell = field<BlockPos>(hit.bytes.data(), blockOffset);
        if (std::abs(double(point.x)) > 30'000'000 || std::abs(double(point.y)) > 4096 ||
            std::abs(double(point.z)) > 30'000'000 || std::abs(int64_t(cell.x)) > 30'000'000 ||
            std::abs(int64_t(cell.y)) > 4096 || std::abs(int64_t(cell.z)) > 30'000'000)
            return std::nullopt;
        return RayIntersection{point, cell, face};
    };
    RayResult result;
    if (type == NativeType::Block) {
        result.block = intersection(abi::Trajectory_hitPositionOffset, abi::Trajectory_hitBlockOffset, abi::Trajectory_hitFaceOffset);
        if (!result.block) return std::nullopt;
    }
    if (hit.bytes[abi::Trajectory_hitLiquidOffset] == 1)
        result.liquid = intersection(abi::Trajectory_liquidPositionOffset, abi::Trajectory_liquidBlockOffset, abi::Trajectory_liquidFaceOffset);
    return result;
}

std::optional<float> PlayerEnvironment::temperatureAt(const BlockSource& source, BlockPos target) const {
    const void* biome = reinterpret_cast<const void*(*)(const void*, const BlockPos*)>(getBiome)(source.source, &target);
    if (!biome) return {};
    const float temperature = reinterpret_cast<float(*)(const void*, const void*, const BlockPos*)>(getTemperature)(
        biome, source.source, &target);
    if (!std::isfinite(temperature)) return {};
    return temperature;
}

void PlayerEnvironment::appendClimate(cJSON* cell, const BlockSource& source, BlockPos target) const {
    const std::optional<float> temperature = temperatureAt(source, target);
    if (temperature) cJSON_AddNumberToObject(cell, "temperature", *temperature);
    else cJSON_AddNullToObject(cell, "temperature");
    const auto packed = reinterpret_cast<uint32_t(*)(const void*, const BlockPos*)>(getBrightness)(source.source, &target);
    if (!(packed & ~0x0f0fU)) {
        cJSON_AddNumberToObject(cell, "blockLight", (packed >> 8) & 15);
        cJSON_AddNumberToObject(cell, "skyLight", packed & 15);
    } else {
        cJSON_AddNullToObject(cell, "blockLight");
        cJSON_AddNullToObject(cell, "skyLight");
    }
}

std::optional<std::string> PlayerEnvironment::readBlockName(void* player, void* client, BlockPos target) const {
    if (!ready(Kind::Blocks) || !ready(Kind::Spatial)) return std::nullopt;
    void* dim = reinterpret_cast<void*(*)(void*)>(dimension)(player);
    if (!dim) return std::nullopt;
    const BlockSource src = openBlocks(client, dim);
    if (!src.source) return std::nullopt;
    const BlockView view = readBlock(src, target);
    if (!view.block) return std::nullopt;
    const void* legacy = field<const void*>(view.block, abi::PlayerEnvironment_blockLegacy);
    if (!legacy) return std::nullopt;
    return blockIdentifier(legacy);
}

bool PlayerEnvironment::regionChunksLoaded(void* player, void* client, int32_t minX, int32_t minZ,
    int32_t maxX, int32_t maxZ, int32_t probeY) const {
    if (!ready(Kind::Blocks) || !ready(Kind::Spatial)) return false;
    void* dim = reinterpret_cast<void*(*)(void*)>(dimension)(player);
    if (!dim) return false;
    const BlockSource src = openBlocks(client, dim);
    if (!src.source) return false;
    const auto chunkFloor = [](int32_t coord) { return (coord >= 0) ? (coord / 16) : ((coord - 15) / 16); };
    const int32_t minCx = chunkFloor(minX);
    const int32_t maxCx = chunkFloor(maxX);
    const int32_t minCz = chunkFloor(minZ);
    const int32_t maxCz = chunkFloor(maxZ);
    const int32_t clampedY = std::clamp(probeY, static_cast<int32_t>(src.minimum), static_cast<int32_t>(src.maximum) - 1);
    for (int32_t cz = minCz; cz <= maxCz; ++cz) {
        for (int32_t cx = minCx; cx <= maxCx; ++cx) {
            if (!readBlock(src, {cx * 16, clampedY, cz * 16}).block) return false;
        }
    }
    return true;
}

}
