#include "PlayerEnvironment.h"
#include "ActorComponents.h"
#include "BlockData.h"
#include "services/Harvest.h"
#include <charconv>
#include <cmath>

namespace infinite::game {
namespace {
enum class AimKind : int32_t { Block, Entity, Miss, MissWithLiquid };
constexpr unsigned aimOriginOffset = 0;
constexpr uint8_t aimFaceCount = 6;
constexpr double aimReach = 7;
constexpr double crosshairTolerance = 0.001;
constexpr double distanceScale = 1000;
constexpr double destroySpeedScale = 10000;
constexpr size_t aimNameTagLimit = 128;

Json aimKind(const char* kind) {
    Json result = object();
    setString(result.get(), "kind", kind);
    return result;
}

Json crosshairResult(bool ok) {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ok", ok);
    setString(result.get(), "source", "hit_detect_system");
    cJSON_AddNumberToObject(result.get(), "range", aimReach);
    return result;
}

Json missedAim(PlayerEnvironment::AimMode mode, const char* kind, const char* code) {
    if (mode == PlayerEnvironment::AimMode::Crosshair) return PlayerEnvironment::crosshairError(code);
    return aimKind(kind);
}

std::string actorType(const void* actor) {
    constexpr size_t maximumName = 96;
    const void* const* table = field<const void* const*>(actor, 0);
    // The Itanium RTTI name is a sequence of length-prefixed class components.
    const void* typeInfo = table[-1];
    const char* name = field<const char*>(typeInfo, sizeof(void*));
    const char* end = name + strnlen(name, maximumName);
    if (end - name == maximumName) throw Error("entity_target_unavailable", "实体类型名称过长");
    if (*name == 'N') ++name;
    std::string type;
    while (name < end && *name != 'E') {
        size_t length = 0;
        const std::from_chars_result field = std::from_chars(name, end, length);
        if (field.ec != std::errc{} || !length || length > static_cast<size_t>(end - field.ptr))
            throw Error("entity_target_unavailable", "无法读取实体类型名称");
        type.assign(field.ptr, length);
        name = field.ptr + length;
    }
    return type;
}

constexpr int32_t ticksPerSecond = 20;
constexpr int32_t timerLimit = 3600 * ticksPerSecond;
int32_t secondsLeft(int32_t ticks) {
    return (ticks + ticksPerSecond - 1) / ticksPerSecond;
}
}

Json PlayerEnvironment::crosshairError(const char* code) {
    Json result = crosshairResult(false);
    setString(result.get(), "error", code);
    return result;
}

Json PlayerEnvironment::crosshairEntity(const void* actor, const std::string& identifier, std::string_view label) const {
    using ActorValue = int32_t(*)(const void*);
    Json result = crosshairResult(true);
    setString(result.get(), "targetType", "entity");
    cJSON* entity = cJSON_AddObjectToObject(result.get(), "entity");
    const std::string type = actorType(actor);
    const bool player = type.find("Player") != type.npos || identifier == "minecraft:player";
    setString(entity, "id", identifier);
    setString(entity, "type", type);
    setString(entity, "displayName", std::string(label));
    cJSON_AddBoolToObject(entity, "isPlayer", player);
    const int32_t hp = reinterpret_cast<ActorValue>(health)(actor);
    const int32_t maximum = reinterpret_cast<ActorValue>(maxHealth)(actor);
    const bool living = hp >= 0 && maximum > 0;
    cJSON_AddBoolToObject(entity, "healthKnown", living);
    if (living) {
        cJSON_AddNumberToObject(entity, "health", hp);
        cJSON_AddNumberToObject(entity, "maxHealth", maximum);
    }
    const bool juvenile = reinterpret_cast<bool(*)(const void*)>(baby)(actor);
    cJSON_AddTrueToObject(entity, "babyKnown");
    cJSON_AddBoolToObject(entity, "isBaby", juvenile);
    int32_t growth = 0;
    if (juvenile) {
        const std::optional<ActorComponent> record = actorComponent(actor, abi::ActorComponent_ageableHash);
        if (record) {
            const void* data = actorComponentData(*record, sizeof(int32_t));
            const int32_t ticks = reinterpret_cast<ActorValue>(age)(data);
            if (ticks < 0 && ticks >= -timerLimit) growth = secondsLeft(-ticks);
        }
    }
    cJSON_AddBoolToObject(entity, "juvenileAgeKnown", growth > 0);
    cJSON_AddNumberToObject(entity, "juvenileGrowUpSeconds", growth);
    std::optional<int32_t> delay;
    if (!player) {
        const std::optional<ActorComponent> record = actorComponent(actor, abi::ActorComponent_breedableHash);
        if (record) {
            const void* data = actorComponentData(*record, abi::Breedable_recordBytes);
            const int32_t ticks = reinterpret_cast<ActorValue>(cooldown)(data);
            // In juveniles this field stores growth configuration. Adults use -1 and 0 for ready.
            if (ticks >= -1 && (juvenile || ticks <= timerLimit)) delay = ticks;
        }
    }
    int32_t cooldownSeconds = 0;
    if (!juvenile && delay && *delay > 0) cooldownSeconds = secondsLeft(*delay);
    cJSON_AddBoolToObject(entity, "breedKnown", delay.has_value());
    cJSON_AddBoolToObject(entity, "breedIsBaby", delay && juvenile);
    cJSON_AddBoolToObject(entity, "canBreed", delay && !juvenile && *delay <= 0);
    cJSON_AddNumberToObject(entity, "breedCooldownSeconds", cooldownSeconds);
    return result;
}

void PlayerEnvironment::appendHarvest(cJSON& target, void* player, const void* block, const std::string& identifier) const {
    using Borrow = const void*(*)(const void*);
    const void* stack = reinterpret_cast<Borrow>(selectedItem)(player);
    const void* item = reinterpret_cast<Borrow>(rendererItem)(stack);
    harvest::Held held;
    if (item) {
        const unsigned char* name = static_cast<const unsigned char*>(reinterpret_cast<Borrow>(itemName)(stack));
        held.id = stringView(name + abi::ItemIdentifier_nameOffset);
        held.itemId = reinterpret_cast<uint32_t(*)(const void*)>(itemId)(item);
        held.empty = false;
        held.canHarvest = reinterpret_cast<bool(*)(const void*, const void*)>(harvestItem)(stack, block);
        held.speed = reinterpret_cast<float(*)(const void*, const void*)>(miningSpeed)(stack, block);
        if (!std::isfinite(held.speed)) throw Error("held_unavailable", "物品挖掘速度无效");
    }
    const harvest::Tool tool = harvest::toolFor(held.id);
    const harvest::Rule rule = harvest::ruleFor(identifier);
    const bool matches = rule.tool == tool.kind && tool.kind != "none";
    const bool swordForWeb = rule.tool == "shears" && rule.drops == harvest::Drops::RequiresTool && tool.kind == "sword";
    const bool shearsForFoliage = rule.tool == "hoe" && tool.kind == "shears";
    const bool effective = matches || swordForWeb || shearsForFoliage;
    const std::string_view verdict = harvest::verdict(rule.drops, held);
    cJSON* mining = cJSON_AddObjectToObject(&target, "mining");
    setString(mining, "ruleSource", "native_hit_native_itemstack_vanilla_display_fallback");
    cJSON_AddTrueToObject(mining, "known");
    cJSON_AddBoolToObject(mining, "unbreakable", rule.drops == harvest::Drops::Unbreakable);
    cJSON_AddBoolToObject(mining, "requiresCorrectToolForDrops", rule.drops == harvest::Drops::RequiresTool);
    cJSON_AddBoolToObject(mining, "emptyHandHarvestKnown", rule.drops == harvest::Drops::Hand);
    cJSON_AddBoolToObject(mining, "emptyHandCanHarvest", rule.drops == harvest::Drops::Hand);
    setString(mining, "preferredTool", std::string(rule.tool));
    setString(mining, "minimumTier", std::string(rule.tier));
    setString(mining, "minimumTierSource", "vanilla_inferred");
    cJSON_AddBoolToObject(mining, "effective", effective);
    cJSON_AddBoolToObject(mining, "canHarvest", verdict == "can_harvest" || verdict == "hand_ok");
    cJSON_AddBoolToObject(mining, "engineCanHarvestKnown", !held.empty);
    cJSON_AddBoolToObject(mining, "engineCanHarvest", held.canHarvest);
    setString(mining, "verdict", std::string(verdict));
    cJSON* hand = cJSON_AddObjectToObject(&target, "held");
    cJSON_AddTrueToObject(hand, "known");
    cJSON_AddBoolToObject(hand, "empty", held.empty);
    setString(hand, "id", held.id);
    cJSON_AddNumberToObject(hand, "itemId", held.itemId);
    cJSON_AddBoolToObject(hand, "isTool", tool.kind != "none");
    setString(hand, "tool", std::string(tool.kind));
    setString(hand, "tier", std::string(tool.tier));
    cJSON_AddBoolToObject(hand, "engineDestroySpeedKnown", !held.empty);
    const double speed = std::nearbyint(held.speed * destroySpeedScale) / destroySpeedScale;
    cJSON_AddNumberToObject(hand, "engineDestroySpeed", speed);
}

std::optional<std::string_view> PlayerEnvironment::actorNameTag(const void* actor) const {
    const EngineString& label = *reinterpret_cast<const EngineString*(*)(const void*)>(nameTag)(actor);
    const std::string_view text = stringView(label);
    if (text.size() > aimNameTagLimit || text.find('\0') != text.npos || !validUtf8(text)) return {};
    return text;
}

Json PlayerEnvironment::aim(void* player, void* client, AimMode mode, uint64_t revision) const {
    using Borrow = const void*(*)(const void*);
    const void* level = reinterpret_cast<Borrow>(actorLevel)(player);
    if (!virtualIs(level, abi::Level_getFishingHitResultVirtualSlot, stockHit))
        return missedAim(mode, "unknown", "no_target_in_range");
    const void* hit = reinterpret_cast<Borrow>(stockHit)(level);
    const AimKind kind = field<AimKind>(hit, abi::Trajectory_hitTypeOffset);
    if (kind == AimKind::Miss || kind == AimKind::MissWithLiquid) return missedAim(mode, "none", "no_target_in_range");
    if (kind != AimKind::Block && kind != AimKind::Entity) return missedAim(mode, "unknown", "no_target_in_range");
    const Vec3 origin = field<Vec3>(hit, aimOriginOffset);
    const Vec3 point = field<Vec3>(hit, abi::Trajectory_hitPositionOffset);
    const double distance = std::hypot(double(point.x) - origin.x, double(point.y) - origin.y, double(point.z) - origin.z);
    const bool hud = mode == AimMode::Crosshair;
    const double limit = hud ? aimReach + crosshairTolerance : aimReach;
    if (!std::isfinite(distance) || distance > limit) return missedAim(mode, "unknown", "no_target_in_range");
    if (kind == AimKind::Block) {
        const uint8_t face = field<uint8_t>(hit, abi::Trajectory_hitFaceOffset);
        if (face >= aimFaceCount) return missedAim(mode, "unknown", "block_target_unavailable");
        const BlockPos position = field<BlockPos>(hit, abi::Trajectory_hitBlockOffset);
        void* currentDimension = reinterpret_cast<void*(*)(void*)>(dimension)(player);
        const BlockView view = readBlock(openBlocks(client, currentDimension), position);
        if (view.error) return missedAim(mode, "unknown", "block_target_unavailable");
        const void* legacy = field<const void*>(view.block, abi::PlayerEnvironment_blockLegacy);
        const std::string identifier = blockIdentifier(legacy);
        if (identifier == "minecraft:air") return missedAim(mode, "unknown", "no_target_in_range");
        Json result = hud ? crosshairResult(true) : aimKind("block");
        const double range = hud ? std::nearbyint(distance * distanceScale) / distanceScale : distance;
        cJSON_AddNumberToObject(result.get(), "distance", range);
        cJSON* block = result.get();
        if (hud) {
            constexpr const char* faces[aimFaceCount] = {"down", "up", "north", "south", "west", "east"};
            setString(result.get(), "targetType", "block");
            setString(result.get(), "face", faces[face]);
            appendHarvest(*result, player, view.block, identifier);
            block = cJSON_AddObjectToObject(result.get(), "block");
            cJSON_AddNumberToObject(block, "legacyId", blockLegacyId(legacy));
        } else {
            appendPosition(result.get(), "hit", point.x, point.y, point.z);
            cJSON_AddNumberToObject(result.get(), "face", face);
        }
        blockFields(*block, position, view.block, identifier);
        return result;
    }
    const void* target = reinterpret_cast<Borrow>(hitEntity)(hit);
    if (!target || target == player || field<uint8_t>(target, abi::Actor_removedOffset) ||
        field<const void*>(target, abi::Actor_registryOffset) != field<const void*>(player, abi::Actor_registryOffset))
        return missedAim(mode, "unknown", "entity_target_unavailable");
    Json result(nullptr, cJSON_Delete);
    if (!hud) {
        result = aimKind("entity");
        cJSON_AddNumberToObject(result.get(), "distance", distance);
        appendPosition(result.get(), "hit", point.x, point.y, point.z);
        cJSON* handle = cJSON_AddObjectToObject(result.get(), "entity");
        setString(handle, "key", std::to_string(actorMap::remoteKey(target)));
        setString(handle, "worldRevision", std::to_string(revision));
        if (mode == AimMode::Basic) return result;
    }
    const std::optional<std::string_view> text = actorNameTag(target);
    const std::string identifier = actorIdentifier(target);
    if (hud) {
        if (!text) return crosshairError("entity_target_unavailable");
        return crosshairEntity(target, identifier, *text);
    }
    cJSON* details = cJSON_AddObjectToObject(result.get(), "entityDetails");
    if (identifier.empty()) cJSON_AddNullToObject(details, "identifier");
    else setString(details, "identifier", identifier);
    if (text) setString(details, "nameTag", std::string(*text));
    else cJSON_AddNullToObject(details, "nameTag");
    return result;
}

}
