#include "PlayerEnvironment.h"
#include "ActorComponents.h"
#include "BlockData.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <numbers>

namespace infinite::game {
namespace {
constexpr uintptr_t aimEntityDispatchCall = 0x408;

void angles(cJSON* sample, const char* name, const float* value) {
    if (!std::isfinite(value[0]) || !std::isfinite(value[1])) return;
    auto* result = cJSON_AddObjectToObject(sample, name);
    cJSON_AddNumberToObject(result, "pitch", value[0]);
    cJSON_AddNumberToObject(result, "yaw", value[1]);
}

constexpr int32_t dayTicks = 24000;
constexpr double lifeObservationRange = 64.0;
constexpr uint64_t glidingMask = uint64_t{1} << 32;

double nightBrightness(int32_t time) {
    constexpr int32_t duskStart = 12000;
    constexpr double fadeTicks = 2000;
    const double dusk = std::clamp((time - duskStart) / fadeTicks, 0.0, 1.0);
    const double dawn = std::clamp((dayTicks - time) / fadeTicks, 0.0, 1.0);
    const double fade = std::min(dusk, dawn);
    return fade * fade * (3 - 2 * fade);
}

}

void PlayerEnvironment::blockFields(cJSON& value, PlayerEnvironment::BlockPos position, const void* block, const std::string& identifier) {
    cJSON_AddNumberToObject(&value, "x", position.x);
    cJSON_AddNumberToObject(&value, "y", position.y);
    cJSON_AddNumberToObject(&value, "z", position.z);
    setString(&value, "id", identifier);
    cJSON_AddNumberToObject(&value, "aux", field<uint16_t>(block, abi::PlayerEnvironment_blockData));
}

void PlayerEnvironment::appendPosition(cJSON* parent, const char* key, double x, double y, double z) {
    auto* value = cJSON_AddObjectToObject(parent, key);
    cJSON_AddNumberToObject(value, "x", x);
    cJSON_AddNumberToObject(value, "y", y);
    cJSON_AddNumberToObject(value, "z", z);
}

bool PlayerEnvironment::finite(const Vec3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

int32_t PlayerEnvironment::coordinate(double value) {
    const auto result = std::floor(value);
    if (!std::isfinite(result) || result < INT32_MIN || result > INT32_MAX)
        throw Error("player_position_unavailable", "玩家坐标无法转换为方块坐标");
    return static_cast<int32_t>(result);
}

bool PlayerEnvironment::virtualIs(const void* object, size_t slot, uintptr_t address) {
    return object && field<const uintptr_t*>(object, 0)[slot] == address;
}

int32_t PlayerEnvironment::chunk(int32_t value) {
    return value / 16 - (value % 16 < 0);
}

void PlayerEnvironment::appendSolar(cJSON* sample, int32_t time) {
    auto phase = double(time) / dayTicks - 0.25;
    phase -= std::floor(phase);
    phase += (0.5 - 0.5 * std::cos(phase * std::numbers::pi) - phase) / 3;
    const auto angle = phase * 2 * std::numbers::pi;
    const auto height = std::clamp(std::cos(angle) / 0.45, 0.0, 1.0);
    const double night = nightBrightness(time);
    appendPosition(sample, "solar", -std::sin(angle), std::cos(angle), 0);
    auto* result = cJSON_GetObjectItemCaseSensitive(sample, "solar");
    cJSON_AddNumberToObject(result, "daylight", height * height * (3 - 2 * height));
    cJSON_AddNumberToObject(result, "nightFactor", night);
    cJSON_AddNumberToObject(sample, "nightFactor", night);
}

void PlayerEnvironment::install(Kind kind, Signatures& signatures) {
    if (ready(kind)) return;
    const auto& image = signatures.image();
    switch (kind) {
    case Kind::Spatial: {
        const auto shape = signatures.resolve("Actor_aabbShapeComponentWitness");
        const auto owner = signatures.resolve("Actor_aabbShapeBoundsOwnerWitness");
        const auto dispatch = signatures.resolve("Actor_aabbShapeBoundsDispatchWitness");
        const auto bounds = signatures.resolve("Actor_aabbShapeBoundsLayoutWitness");
        signatures.resolve("Actor_aabbShapeDenseTailWitness");
        if (bounds != owner + 0x268 || image.branch(dispatch + 18 * 4) != shape ||
            image.branch(dispatch + 56 * 4) != owner)
            throw Error("game_signature", "玩家碰撞箱与组件布局的调用关系已变化");
        const auto air = signatures.resolve("Actor_getCurrentAirSupply");
        if (image.branch(air + abi::NavigationWater_airCall) !=
            signatures.resolve("BreathableComponent_getCurrentAirSupply"))
            throw Error("game_signature", "玩家空气值与组件读取的调用关系已变化");
        signatures.resolve("Actor_isOnGroundComponent");
        signatures.resolve("Actor_isHeadInWaterComponent");
        position = signatures.resolve("Actor_getPositionRef");
        dimension = signatures.resolve("Actor_getDimension");
        break;
    }
    case Kind::Blocks: {
        signatures.resolve("Block_getData");
        signatures.resolve("BlockLegacy_getId");
        const auto witness = signatures.resolve("BlockLegacy_canonicalNameWitness");
        const auto thunk = image.branch(witness + 44 * 4);
        const auto leaf = image.branch(thunk, false);
        if (image.instruction(leaf) != 0x91002000U || image.instruction(leaf + 4) != 0xd65f03c0U)
            throw Error("game_signature", "方块规范名称的字符串布局已变化");
        region = signatures.resolve("ClientInstance_getRegion");
        getBlock = signatures.resolve("BlockSource_getBlock");
        break;
    }
    case Kind::Clock:
        signatures.resolve("Dimension_skyLocalTimeGetter");
        signatures.resolve("Dimension_levelPointerWitness");
        dimensionId = signatures.resolve("Dimension_skyIdGetter");
        levelTime = signatures.resolve("Level_skyTimeGetter");
        levelData = signatures.resolve("Level_climateLevelDataGetter");
        mutableLevelData = signatures.resolve("Level_skyMutableDataGetter");
        if (image.branch(levelTime + 24, false) != signatures.resolve("LevelData_skyTimeGetter"))
            throw Error("game_signature", "世界时间与 LevelData 的调用关系已变化");
        signatures.resolve("Dimension_skyWeatherGetter");
        signatures.resolve("Weather_skyRainGetter");
        signatures.resolve("Weather_skyLightningGetter");
        break;
    case Kind::Identifiers: {
        const auto query = signatures.resolve("BuildingRpc_localIdQueryWitness");
        if (image.branch(query + 0xa4) != signatures.resolve("BuildingRpc_uniqueIdWitness"))
            throw Error("game_signature", "玩家身份读取的调用关系已变化");
        signatures.resolve("PlayerFacts_uidComponent");
        signatures.resolve("PlayerFacts_runtimeComponent");
        break;
    }
    case Kind::Rotation:
        rotation = signatures.resolve("Actor_getCurrentRotation");
        previousRotation = signatures.resolve("Actor_getPreviousRotation");
        break;
    case Kind::State: {
        signatures.resolve("Actor_gameTypeComponentWitness");
        signatures.resolve("Actor_spectatorCompareWitness");
        const auto flags = signatures.resolve("ActorData_getFlag");
        const auto status = signatures.resolve("Actor_getStatusFlag");
        const auto sleeping = signatures.resolve("Molang_isSleepingEvaluator");
        const auto swimming = signatures.resolve("NavigationWater_swim");
        if (image.branch(status + 4, false) != flags || image.branch(sleeping + 0x14) != status ||
            image.branch(swimming + 8, false) != flags)
            throw Error("game_signature", "玩家状态标志的调用关系已变化");
        usingItem = signatures.resolve("NavigationFood_isUsing");
        if (image.branch(signatures.resolve("NavigationFood_releaseSdkWitness") + 0x24) != usingItem ||
            image.branch(usingItem + 0xc) != signatures.resolve("NavigationFood_useStackEmpty"))
            throw Error("game_signature", "玩家物品使用状态的调用关系已变化");
        break;
    }
    case Kind::Health:
        signatures.resolve("PlayerFacts_healthLeaf");
        signatures.resolve("PlayerFacts_maxHealthLeaf");
        health = signatures.resolve("Actor_getHealth");
        maxHealth = signatures.resolve("Actor_getMaxHealth");
        break;
    case Kind::Hunger: {
        const auto client = signatures.resolve("NavigationFood_hungerClientWitness");
        const auto reader = signatures.resolve("NavigationFood_attributeReader");
        const auto constructor = signatures.resolve("NavigationFood_attributeCtor");
        hungerDefinition = signatures.resolve("NavigationFood_hungerDefinitionGot");
        if (image.branch(client + 0x60) != reader ||
            image.branch(reader + 0x10) != signatures.resolve("NavigationFood_attributeComponent") ||
            image.branch(reader + 0x20, false) != signatures.resolve("NavigationFood_attributeMap") ||
            image.branch(constructor + 0x38) != signatures.resolve("NavigationFood_hashedNameCopy") ||
            image.branch(client + 0x78) != signatures.resolve("NavigationFood_hungerValue") ||
            image.pageAddress(client + 0x54, client + 0x5c) != hungerDefinition)
            throw Error("game_signature", "饥饿值属性与定义的调用关系已变化");
        break;
    }
    case Kind::Hardness: {
        const auto getter = signatures.resolve("Block_getDestroySpeed");
        const auto leaf = image.branch(getter + 4, false);
        if (image.instruction(getter) != 0x91028000U || image.instruction(leaf) != 0xbd403c00U ||
            image.instruction(leaf + 4) != 0xd65f03c0U)
            throw Error("game_signature", "方块硬度读取布局已变化");
        break;
    }
    case Kind::Climate:
        getBiome = signatures.resolve("BlockSource_getBiome");
        getTemperature = signatures.resolve("Biome_getTemperature");
        getBrightness = signatures.resolve("BlockSource_getPackedBrightness");
        break;
    case Kind::Ray: {
        const auto query = signatures.resolve("NativeCamera_apiRayQuery");
        const auto release = signatures.resolve("Trajectory_deleteOwner");
        const auto table = signatures.resolve("Trajectory_sourceTable");
        const auto method = signatures.resolve("Trajectory_blockClip");
        if (image.branch(query + 51 * 4) != release || image.branch(query + 71 * 4) != release ||
            image.pointer(table + abi::Trajectory_clipSlot * 8) != method)
            throw Error("game_signature", "方块射线与命中对象释放的调用关系已变化");
        rayFilter = signatures.resolve("Trajectory_filterGot");
        clip = method;
        sourceTable = table;
        releaseHit = release;
        break;
    }
    case Kind::Surface:
        signatures.resolve("LevelChunk_nonAirUpperBoundWitness");
        signatures.resolve("SubChunk_uniformAirWitness");
        uniformPaletteTable = signatures.resolve("BlockPalette_zeroBitAddressPoint");
        if (image.pointer(uniformPaletteTable + abi::Surface_uniformSlot * sizeof(uintptr_t)) !=
            signatures.resolve("BlockPalette_zeroBitUniformWitness"))
            throw Error("game_signature", "空分节调色板与比较函数的归属已变化");
        break;
    case Kind::Aim: {
        const uintptr_t dispatch = signatures.resolve("AutoFishing_useItemDispatch");
        const uintptr_t entityGetter = signatures.resolve("HitResult_getEntity");
        if (image.branch(dispatch + aimEntityDispatchCall) != entityGetter)
            throw Error("game_signature", "准星命中与实体解析的调用关系已变化");
        signatures.resolve("Level_getFishingHitResultLeafWitness");
        signatures.resolve("Actor_getDefinitionIdentifierComponent");
        stockHit = signatures.resolve("Level_getFishingHitResult");
        nameTag = signatures.resolve("Actor_getNameTag");
        actorLevel = signatures.resolve("Actor_getLevel");
        dimension = signatures.resolve("Actor_getDimension");
        hitEntity = entityGetter;
        break;
    }
    case Kind::Crosshair:
        selectedItem = signatures.resolve("LocalPlayer_getSelectedItem");
        rendererItem = signatures.resolve("ItemStack_rendererItem");
        itemId = signatures.resolve("Item_getId");
        itemName = signatures.resolve("ItemStack_getIdentifierRef");
        harvestItem = signatures.resolve("ItemStack_CanHarvestForMining");
        miningSpeed = signatures.resolve("ItemStack_GetDestroySpeedForBlock");
        baby = signatures.resolve("Actor_isBaby");
        age = signatures.resolve("AgeableComponent_getAge");
        cooldown = signatures.resolve("BreedableComponent_getCooldown");
        break;
    case Kind::Count:
        throw Error("game_reader", "未知玩家环境读取器");
    }
    installed[static_cast<size_t>(kind)] = true;
}

std::optional<PlayerEnvironment::Location> PlayerEnvironment::actorLocation(void* actor) const {
    static_assert(sizeof(Shape) == 32);
    const std::optional<ActorComponent> component = actorComponent(actor, abi::PlayerEnvironment_shapeHash);
    const Vec3* rawPosition = reinterpret_cast<const Vec3*(*)(void*)>(position)(actor);
    if (!component || !rawPosition) return {};
    const Vec3 point = *rawPosition;
    const Shape shape = field<Shape>(actorComponentData(*component, sizeof(Shape)), 0);
    if (!finite(point) || !finite(shape.lower) || !finite(shape.upper) ||
        shape.lower.x > shape.upper.x || shape.lower.y > shape.upper.y || shape.lower.z > shape.upper.z) return {};
    const BlockPos feet{coordinate(point.x), coordinate(shape.lower.y), coordinate(point.z)};
    return Location{point, shape, feet};
}

PlayerEnvironment::Location PlayerEnvironment::locate(void* player) const {
    const std::optional<Location> location = actorLocation(player);
    if (!location) throw Error("player_position_unavailable", "玩家位置或碰撞箱暂不可用");
    return *location;
}

PlayerEnvironment::Position PlayerEnvironment::playerPosition(void* player) const {
    const Location location = locate(player);
    return {{location.point.x, location.point.y, location.point.z}, location.shape.lower.y};
}

uint64_t PlayerEnvironment::recordAnchor(uint64_t revision, const Position& position, const ActorFacts& facts) {
    std::lock_guard lock(anchorMutex);
    if (revision != anchorRevision) {
        anchorRevision = revision;
        lastActor = {};
    }
    const bool identified = facts.runtime != 0 && facts.unique != -1 && facts.health >= 0;
    if (identified && (facts.runtime != lastActor.runtime ||
        facts.unique != lastActor.unique || (lastActor.health == 0 && facts.health > 0))) ++actorLife;
    if (identified) lastActor = facts;
    const uint64_t life = identified ? actorLife : 0;
    anchor = Anchor{position, facts.health > 0 ? life : 0};
    anchorTime = std::chrono::steady_clock::now();
    return life;
}

void PlayerEnvironment::trackPlayer(void* player, uint64_t revision, const Position& position) {
    recordAnchor(revision, position, actorFacts(player));
}

std::optional<PlayerEnvironment::Anchor> PlayerEnvironment::playerAnchor(uint64_t revision) const {
    constexpr std::chrono::milliseconds freshness{250};
    std::lock_guard lock(anchorMutex);
    if (anchorRevision != revision || std::chrono::steady_clock::now() - anchorTime > freshness) return {};
    return anchor;
}

void PlayerEnvironment::clearPlayerAnchor() {
    std::lock_guard lock(anchorMutex);
    anchor.reset();
    remoteAnchors.clear();
}

Json PlayerEnvironment::capture(void* player, void* client, int dx, int dy, int dz, uint64_t revision) {
    const auto [point, shape, feet] = locate(player);
    const BlockPos target{coordinate(double(feet.x) + dx), coordinate(double(feet.y) + dy), coordinate(double(feet.z) + dz)};
    auto result = object();
    cJSON_AddNumberToObject(result.get(), "x", point.x);
    cJSON_AddNumberToObject(result.get(), "y", point.y);
    cJSON_AddNumberToObject(result.get(), "z", point.z);
    cJSON_AddNumberToObject(result.get(), "feetY", shape.lower.y);
    cJSON_AddBoolToObject(result.get(), "onGround", hasActorComponent(player, abi::PlayerEnvironment_groundHash));
    cJSON_AddBoolToObject(result.get(), "headInWater", hasActorComponent(player, abi::PlayerEnvironment_headWaterHash));
    auto* box = cJSON_AddObjectToObject(result.get(), "aabb");
    appendPosition(box, "lower", shape.lower.x, shape.lower.y, shape.lower.z);
    appendPosition(box, "upper", shape.upper.x, shape.upper.y, shape.upper.z);
    appendPosition(result.get(), "feetBlock", feet.x, feet.y, feet.z);
    const auto air = actorComponent(player, abi::NavigationWater_airHash);
    if (air) {
        const auto ticks = field<int16_t>(actorComponentData(*air, abi::NavigationWater_airStride), abi::NavigationWater_airOffset);
        if (ticks >= 0) cJSON_AddNumberToObject(result.get(), "airTicks", ticks);
    }
    auto* currentDimension = reinterpret_cast<void*(*)(void*)>(dimension)(player);
    if (ready(Kind::Blocks)) appendBlock(result.get(), client, currentDimension, target);
    else {
        cJSON_AddNullToObject(result.get(), "block");
        setString(result.get(), "blockError", "block_reader_unavailable");
    }
    if (ready(Kind::Clock)) appendClock(result.get(), currentDimension);
    const ActorFacts facts = actorFacts(player);
    appendActor(result.get(), player, facts);
    const uint64_t life = recordAnchor(revision, {{point.x, point.y, point.z}, shape.lower.y}, facts);
    if (life) setString(result.get(), "entityLife", std::to_string(life));
    return result;
}

PlayerEnvironment::ActorFacts PlayerEnvironment::actorFacts(void* player) const {
    ActorFacts facts;
    if (ready(Kind::Identifiers)) {
        const std::optional<ActorComponent> unique = actorComponent(player, abi::PlayerFacts_uidHash);
        if (unique) facts.unique = field<int64_t>(actorComponentData(*unique, sizeof(int64_t)), 0);
        const std::optional<ActorComponent> runtime = actorComponent(player, abi::PlayerFacts_runtimeHash);
        if (runtime) facts.runtime = field<uint64_t>(actorComponentData(*runtime, sizeof(uint64_t)), 0);
    }
    if (ready(Kind::Health)) {
        const int32_t maximum = reinterpret_cast<int32_t(*)(void*)>(maxHealth)(player);
        const int32_t current = reinterpret_cast<int32_t(*)(void*)>(health)(player);
        constexpr int32_t maxReasonableHealth = 1'000'000;
        if (maximum > 0 && current >= 0 && current <= maxReasonableHealth) {
            facts.health = current;
            facts.maxHealth = maximum;
        }
    }
    return facts;
}

std::optional<float> PlayerEnvironment::ambientTemperature(void* player, void* client) const {
    assert(ready(Kind::Spatial));
    assert(ready(Kind::Blocks));
    assert(ready(Kind::Climate));
    const Location location = locate(player);
    void* currentDimension = reinterpret_cast<void*(*)(void*)>(dimension)(player);
    const BlockSource source = openBlocks(client, currentDimension);
    if (source.error) return {};
    return temperatureAt(source, location.feet);
}

PlayerEnvironment::Locomotion PlayerEnvironment::locomotion(void* player) const {
    assert(ready(Kind::Spatial));
    assert(ready(Kind::State));
    const std::optional<ActorComponent> component = actorComponent(player, abi::PlayerFacts_flagHash);
    if (!component) throw Error("player_state_unavailable", "玩家状态组件不可用");
    const auto flags = field<std::array<uint64_t, 2>>(actorComponentData(*component, 16), 0);
    return {
        hasActorComponent(player, abi::PlayerEnvironment_groundHash),
        (flags[0] & (uint64_t{1} << abi::NavigationWater_sprintBit)) != 0,
        (flags[0] & glidingMask) != 0};
}

std::vector<DeathDissolve::ActorSample> PlayerEnvironment::entityLife(void* player) const {
    assert(ready(Kind::Spatial));
    assert(ready(Kind::Health));
    const Position origin = playerPosition(player);
    std::vector<DeathDissolve::ActorSample> result;
    const auto append = [&](void* actor, uint64_t key, bool local) {
        const std::optional<Location> location = actorLocation(actor);
        if (!location) return;
        const ActorFacts facts = actorFacts(actor);
        int32_t maxHp = facts.maxHealth;
        int32_t hp = facts.health;
        if (maxHp <= 0) {
            const int32_t rawMax = reinterpret_cast<int32_t(*)(void*)>(maxHealth)(actor);
            const int32_t rawHp = reinterpret_cast<int32_t(*)(void*)>(health)(actor);
            if (rawMax > 0) {
                maxHp = rawMax;
                hp = std::clamp(rawHp, 0, rawMax);
            } else if (facts.runtime != 0) {
                maxHp = 1;
                hp = 1;
            } else {
                return;
            }
        }
        const double dx = double(location->point.x) - origin.point[0];
        const double dz = double(location->point.z) - origin.point[2];
        if (!local && dx * dx + dz * dz > lifeObservationRange * lifeObservationRange) return;
        const double height = std::max(0.2, double(location->shape.upper.y - location->shape.lower.y));
        const double width = std::max({0.2, double(location->shape.upper.x - location->shape.lower.x),
            double(location->shape.upper.z - location->shape.lower.z)});
        result.push_back({key, {location->point.x, location->shape.lower.y, location->point.z}, height,
            hp, maxHp, facts.runtime, width});
    };
    append(player, 0, true);
    void* currentDimension = reinterpret_cast<void*(*)(void*)>(dimension)(player);
    if (currentDimension) {
        visitRemoteActors(player, currentDimension, [&](void* actor) {
            append(actor, actorMap::remoteKey(actor), false);
            return true;
        });
    }
    return result;
}

void PlayerEnvironment::appendActor(cJSON* sample, void* player, const ActorFacts& facts) const {
    if (facts.unique != -1) setString(sample, "uniqueId", std::to_string(facts.unique));
    if (facts.runtime) setString(sample, "runtimeId", std::to_string(facts.runtime));
    if (ready(Kind::Rotation)) {
        const auto* current = reinterpret_cast<const float*(*)(void*)>(rotation)(player);
        if (current) {
            angles(sample, "rotation", current);
            angles(sample, "rotationPrev", reinterpret_cast<const float*(*)(void*)>(previousRotation)(player));
        }
    }
    if (ready(Kind::State)) {
        const auto mode = actorComponent(player, abi::PlayerFacts_gameTypeHash);
        if (mode) {
            const auto value = field<int32_t>(actorComponentData(*mode, sizeof(int32_t)), 0);
            constexpr std::array<int32_t, 5> supported = {0, 1, 2, 5, 6};
            if (std::find(supported.begin(), supported.end(), value) != supported.end())
                cJSON_AddNumberToObject(sample, "gameType", value);
        }
        const auto component = actorComponent(player, abi::PlayerFacts_flagHash);
        if (component) {
            const auto flags = field<std::array<uint64_t, 2>>(actorComponentData(*component, 16), 0);
            cJSON_AddBoolToObject(sample, "sprinting", (flags[0] & (uint64_t{1} << abi::NavigationWater_sprintBit)) != 0);
            cJSON_AddBoolToObject(sample, "swimming", (flags[0] & (uint64_t{1} << abi::NavigationWater_swimBit)) != 0);
            cJSON_AddBoolToObject(sample, "gliding", (flags[0] & glidingMask) != 0);
            cJSON_AddBoolToObject(sample, "sleeping", (flags[1] & (uint64_t{1} << (76 - 64))) != 0);
        }
        cJSON_AddBoolToObject(sample, "usingItem", reinterpret_cast<bool(*)(void*)>(usingItem)(player));
    }
    if (facts.health >= 0) {
        cJSON_AddNumberToObject(sample, "health", facts.health);
        cJSON_AddNumberToObject(sample, "maxHealth", facts.maxHealth);
    }
    if (ready(Kind::Hunger)) appendHunger(sample, player);
}

void PlayerEnvironment::appendHunger(cJSON* sample, void* player) const {
    const auto component = actorComponent(player, abi::NavigationFood_attributeHash);
    const auto* definition = field<const void*>(reinterpret_cast<const void*>(hungerDefinition), 0);
    if (!component || !definition) return;
    if (stringView(field<EngineString>(definition, abi::NavigationFood_attributeNameOffset)) != "minecraft:player.hunger") return;
    const auto* attributes = actorComponentData(*component, abi::NavigationFood_attributeStride);
    const auto* begin = field<const uint32_t*>(attributes, 0);
    const auto* end = field<const uint32_t*>(attributes, 8);
    if (begin == end) return;
    const auto id = field<uint32_t>(definition, 4);
    const auto* key = std::lower_bound(begin, end, id);
    if (key == end || *key != id) return;
    const auto* values = field<const unsigned char*>(attributes, 24) +
        size_t(key - begin) * abi::NavigationFood_attributeValueStride;
    const auto maximum = field<float>(values, abi::PlayerFacts_attributeMaximum);
    const auto current = field<float>(values, abi::NavigationFood_attributeCurrentOffset);
    if (std::isfinite(maximum) && std::isfinite(current) && maximum >= 0 && maximum <= 20 && current >= 0 && current <= maximum)
        cJSON_AddNumberToObject(sample, "hunger", static_cast<int>(current));
}

void PlayerEnvironment::appendBlock(cJSON* sample, void* client, void* dimension, BlockPos target) const {
    const auto view = readBlock(openBlocks(client, dimension), target);
    if (view.error) {
        cJSON_AddNullToObject(sample, "block");
        setString(sample, "blockError", view.error);
        return;
    }
    cJSON_AddItemToObject(sample, "block", describeBlock(view.block, target).release());
    cJSON_AddNumberToObject(sample, "minY", view.minimum);
    cJSON_AddNumberToObject(sample, "maxYExclusive", view.maximum);
}

PlayerEnvironment::BlockSource PlayerEnvironment::openBlocks(void* client, void* dimension) const {
    if (!virtualIs(client, abi::PlayerEnvironment_regionSlot, region))
        return {nullptr, nullptr, 0, 0, "block_reader_unavailable"};
    auto* source = reinterpret_cast<void*(*)(void*)>(region)(client);
    if (!virtualIs(source, abi::BlockSource_blockVirtualSlot, getBlock) ||
        field<void*>(source, abi::PlayerEnvironment_sourceDimension) != dimension ||
        field<uint8_t>(source, abi::PlayerEnvironment_sourceMode))
        return {nullptr, nullptr, 0, 0, "block_source_unavailable"};
    const auto minimum = field<int16_t>(source, abi::PlayerEnvironment_sourceMinY);
    const auto maximum = field<int16_t>(source, abi::PlayerEnvironment_sourceMaxY);
    if (minimum >= maximum) return {nullptr, nullptr, 0, 0, "block_source_unavailable"};
    return {source, dimension, minimum, maximum};
}

PlayerEnvironment::BlockView PlayerEnvironment::readBlock(const BlockSource& context, BlockPos target) const {
    if (context.error) return {nullptr, 0, 0, context.error};
    const auto [source, dimension, minimum, maximum, error] = context;
    if (target.y < minimum || target.y >= maximum)
        return {nullptr, 0, 0, "block_out_of_world"};
    using ReadBlock = const void*(*)(void*, const BlockPos*);
    const auto read = reinterpret_cast<ReadBlock>(getBlock);
    const BlockPos top{target.x, maximum - 1, target.z};
    const void* block = read(source, &top);
    const auto* control = field<const void*>(source, abi::PlayerEnvironment_sourceChunkControl);
    const auto* loaded = field<const void*>(source, abi::PlayerEnvironment_sourceChunk);
    if (field<int32_t>(source, abi::PlayerEnvironment_sourceChunkX) != chunk(target.x) ||
        field<int32_t>(source, abi::PlayerEnvironment_sourceChunkZ) != chunk(target.z) ||
        !control || field<int64_t>(control, 8) < 0 || !loaded ||
        field<void*>(loaded, abi::PlayerEnvironment_chunkDimension) != dimension)
        return {nullptr, 0, 0, "chunk_unloaded"};
    if (target.y != top.y) block = read(source, &target);
    if (!block || !field<const void*>(block, abi::PlayerEnvironment_blockLegacy))
        return {nullptr, 0, 0, "block_unavailable"};
    const auto* legacy = field<const void*>(block, abi::PlayerEnvironment_blockLegacy);
    if (stringView(static_cast<const unsigned char*>(legacy) + abi::PlayerEnvironment_blockName).empty())
        return {nullptr, 0, 0, "block_unavailable"};
    return {block, minimum, maximum};
}

Json PlayerEnvironment::describeBlock(const void* block, BlockPos target) const {
    const void* legacy = field<const void*>(block, abi::PlayerEnvironment_blockLegacy);
    Json result = object();
    blockFields(*result, target, block, blockIdentifier(legacy));
    cJSON_AddNumberToObject(result.get(), "legacyId", blockLegacyId(legacy));
    return result;
}

std::optional<int32_t> PlayerEnvironment::readClock(const void* dimension) const {
    if (!virtualIs(dimension, abi::Dimension_climateIdVirtualSlot, dimensionId)) return {};
    const auto* level = field<const void*>(dimension, abi::Dimension_levelOffset);
    if (!virtualIs(level, abi::Level_skyTimeVirtualSlot, levelTime) ||
        !virtualIs(level, abi::Level_climateLevelDataVirtualSlot, levelData) ||
        !virtualIs(level, abi::Level_climateSecondaryDataVirtualSlot, mutableLevelData)) return {};
    const auto local = field<uint8_t>(dimension, abi::PlayerEnvironment_useLocalTime);
    int32_t time;
    if (local == 1) time = field<int32_t>(dimension, abi::PlayerEnvironment_localTime);
    else if (local == 0) {
        const auto* data = field<const void*>(level, abi::PlayerEnvironment_levelData);
        if (!data) return {};
        time = field<int32_t>(data, abi::PlayerEnvironment_dataTime);
    } else return {};
    if (time < 0) return {};
    return time % dayTicks;
}

float PlayerEnvironment::nightSkyBrightness(void* player) const {
    const void* current = reinterpret_cast<const void*(*)(void*)>(dimension)(player);
    const std::optional<int32_t> time = readClock(current);
    if (!time || reinterpret_cast<int32_t(*)(const void*)>(dimensionId)(current) != 0) return 0;
    return static_cast<float>(nightBrightness(*time));
}

std::optional<std::array<float, 2>> PlayerEnvironment::weather(void* player) const {
    const void* current = reinterpret_cast<const void*(*)(void*)>(dimension)(player);
    if (!virtualIs(current, abi::Dimension_climateIdVirtualSlot, dimensionId) ||
        reinterpret_cast<int32_t(*)(const void*)>(dimensionId)(current) != 0) return {};
    const void* currentWeather = field<const void*>(current, abi::PlayerEnvironment_weather);
    if (!currentWeather) return {};
    const float rain = field<float>(currentWeather, abi::PlayerEnvironment_rain);
    const float lightning = field<float>(currentWeather, abi::PlayerEnvironment_lightning);
    if (!std::isfinite(rain) || rain < 0 || rain > 1 ||
        !std::isfinite(lightning) || lightning < 0 || lightning > 1)
        throw Error("game_weather", "游戏天气强度超出范围");
    return std::array<float, 2>{rain, lightning};
}

bool PlayerEnvironment::headInWater(void* player) const {
    return hasActorComponent(player, abi::PlayerEnvironment_headWaterHash);
}

void PlayerEnvironment::appendClock(cJSON* sample, void* dimension) const {
    const std::optional<int32_t> time = readClock(dimension);
    if (!time) return;
    cJSON_AddNumberToObject(sample, "timeOfDay", *time);
    if (reinterpret_cast<int32_t(*)(void*)>(dimensionId)(dimension) != 0) return;
    appendSolar(sample, *time);
    const auto* weather = field<const void*>(dimension, abi::PlayerEnvironment_weather);
    if (!weather) return;
    const auto rain = field<float>(weather, abi::PlayerEnvironment_rain);
    const auto lightning = field<float>(weather, abi::PlayerEnvironment_lightning);
    if (!std::isfinite(rain) || rain < 0 || rain > 1 || !std::isfinite(lightning) || lightning < 0 || lightning > 1) return;
    cJSON_AddNumberToObject(sample, "rainLevel", rain);
    cJSON_AddNumberToObject(sample, "lightningLevel", lightning);
    cJSON_AddBoolToObject(sample, "raining", rain > 0);
    cJSON_AddBoolToObject(sample, "thundering", lightning > 0);
    auto* sun = cJSON_GetObjectItemCaseSensitive(sample, "solar");
    cJSON_AddBoolToObject(sun, "directSunlight", cJSON_GetObjectItemCaseSensitive(sun, "daylight")->valuedouble > 0 && rain == 0 && lightning == 0);
}

}
