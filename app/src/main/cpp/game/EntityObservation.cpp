#include "PlayerEnvironment.h"
#include "ActorComponents.h"
#include <cassert>

namespace infinite::game {
namespace {

constexpr unsigned boundsField = 1;
constexpr unsigned identifierField = 2;
constexpr unsigned nameTagField = 4;
constexpr std::chrono::milliseconds anchorFreshness{250};

}

Json PlayerEnvironment::observedEntity(void* actor, bool local, uint64_t revision, unsigned fields) {
    const ActorFacts facts = actorFacts(actor);
    if (facts.health == 0 && facts.maxHealth > 0) return {nullptr, cJSON_Delete};
    const std::optional<Location> location = actorLocation(actor);
    if (!location) return {nullptr, cJSON_Delete};
    const Vec3& point = location->point;
    const Shape& shape = location->shape;
    uint64_t key = actorMap::remoteKey(actor);
    if (local) {
        const Position anchor{{point.x, point.y, point.z}, shape.lower.y};
        key = recordAnchor(revision, anchor, facts);
        if (!key) return {nullptr, cJSON_Delete};
    }
    Json row = object();
    setString(row.get(), "key", std::to_string(key));
    cJSON_AddBoolToObject(row.get(), "local", local);
    cJSON_AddNumberToObject(row.get(), "x", point.x);
    cJSON_AddNumberToObject(row.get(), "y", point.y);
    cJSON_AddNumberToObject(row.get(), "z", point.z);
    cJSON_AddNumberToObject(row.get(), "width", shape.upper.x - shape.lower.x);
    cJSON_AddNumberToObject(row.get(), "height", shape.upper.y - shape.lower.y);
    cJSON_AddNumberToObject(row.get(), "ageMs", 0);
    if (facts.health >= 0 && facts.maxHealth > 0) {
        cJSON_AddNumberToObject(row.get(), "health", facts.health);
        cJSON_AddNumberToObject(row.get(), "maxHealth", facts.maxHealth);
    }
    if (fields & boundsField) {
        cJSON* bounds = cJSON_AddObjectToObject(row.get(), "bounds");
        appendPosition(bounds, "min", shape.lower.x, shape.lower.y, shape.lower.z);
        appendPosition(bounds, "max", shape.upper.x, shape.upper.y, shape.upper.z);
    }
    if (fields & identifierField) {
        const std::string identifier = local ? "minecraft:player" : actorIdentifier(actor);
        if (identifier.empty()) cJSON_AddNullToObject(row.get(), "identifier");
        else setString(row.get(), "identifier", identifier);
    }
    if (fields & nameTagField) {
        const std::optional<std::string_view> name = actorNameTag(actor);
        if (!name || name->empty()) cJSON_AddNullToObject(row.get(), "nameTag");
        else setString(row.get(), "nameTag", std::string(*name));
    }
    return row;
}

Json PlayerEnvironment::entities(void* player, uint64_t revision, unsigned fields, std::optional<uint64_t> key) {
    Json result = object();
    if (key && *key < actorMap::remoteKeyBase) {
        Json local = observedEntity(player, true, revision, fields);
        if (local && stringField(local.get(), "key") == std::to_string(*key))
            cJSON_AddItemToObject(result.get(), "entity", local.release());
        else cJSON_AddNullToObject(result.get(), "entity");
        return result;
    }
    void* currentDimension = reinterpret_cast<void*(*)(void*)>(dimension)(player);
    if (!currentDimension) throw Error("entity_observer_unavailable", "当前维度不可用");
    if (key) {
        Json row(nullptr, cJSON_Delete);
        if (actorMap::isRemoteKey(*key)) {
            void* actor = remoteActor(player, currentDimension, *key);
            if (actor) row = observedEntity(actor, false, revision, fields);
        }
        if (row) cJSON_AddItemToObject(result.get(), "entity", row.release());
        else cJSON_AddNullToObject(result.get(), "entity");
        return result;
    }
    cJSON* rows = cJSON_AddArrayToObject(result.get(), "entities");
    Json local = observedEntity(player, true, revision, fields);
    if (local) cJSON_AddItemToArray(rows, local.release());
    visitRemoteActors(player, currentDimension, [&](void* actor) {
        Json row = observedEntity(actor, false, revision, fields);
        if (row) cJSON_AddItemToArray(rows, row.release());
        return true;
    });
    return result;
}

void PlayerEnvironment::visitRemoteActors(const void* player, void* currentDimension,
    const std::function<bool(void*)>& visit) const {
    const unsigned char* map = actorMap::data(currentDimension);
    const size_t count = field<size_t>(map, actorMap::bucketCountOffset);
    const void* const* buckets = field<const void* const*>(map, actorMap::bucketsOffset);
    const void* registry = field<const void*>(player, abi::Actor_registryOffset);
    const void* level = field<const void*>(currentDimension, abi::Dimension_levelOffset);
    for (size_t bucket = 0; bucket < count; ++bucket) {
        const void* previous = buckets[bucket];
        if (!previous) continue;
        for (const void* node = field<const void*>(previous, actorMap::nextOffset); node;
            node = field<const void*>(node, actorMap::nextOffset)) {
            const uint64_t hash = field<uint64_t>(node, actorMap::hashOffset);
            if (actorMap::bucket(count, hash) != bucket) break;
            void* actor = actorMap::actor(node, registry, level);
            if (!actor || actor == player) continue;
            if (reinterpret_cast<void*(*)(void*)>(dimension)(actor) != currentDimension) continue;
            if (!visit(actor)) return;
        }
    }
}

void* PlayerEnvironment::remoteActor(void* player, void* currentDimension, uint64_t key) const {
    assert(actorMap::isRemoteKey(key));
    const uint32_t context = static_cast<uint32_t>(key - actorMap::remoteKeyBase);
    const void* registry = field<const void*>(player, abi::Actor_registryOffset);
    const void* level = field<const void*>(currentDimension, abi::Dimension_levelOffset);
    void* actor = actorMap::actorFromContext(context, registry, level);
    if (!actor || actor == player || reinterpret_cast<void*(*)(void*)>(dimension)(actor) != currentDimension) return nullptr;
    return actor;
}

void PlayerEnvironment::trackEntities(void* player, uint64_t revision, std::span<const uint64_t> keys) {
    std::vector<EntityAnchor> next;
    void* currentDimension = reinterpret_cast<void*(*)(void*)>(dimension)(player);
    if (currentDimension) {
        next.reserve(keys.size());
        for (uint64_t key : keys) {
            void* actor = remoteActor(player, currentDimension, key);
            if (!actor) continue;
            const std::optional<Location> location = actorLocation(actor);
            if (!location) continue;
            const Vec3& point = location->point;
            next.push_back({key, {point.x, point.y, point.z}});
        }
    }
    std::lock_guard lock(anchorMutex);
    remoteAnchors = std::move(next);
    entityAnchorRevision = revision;
    entityAnchorTime = std::chrono::steady_clock::now();
}

std::vector<PlayerEnvironment::EntityAnchor> PlayerEnvironment::entityAnchors(uint64_t revision) const {
    std::lock_guard lock(anchorMutex);
    if (entityAnchorRevision != revision || std::chrono::steady_clock::now() - entityAnchorTime > anchorFreshness)
        return {};
    return remoteAnchors;
}

std::vector<PlayerEnvironment::EntityBounds> PlayerEnvironment::entityBounds(void* player) const {
    assert(ready(Kind::Spatial));
    void* currentDimension = reinterpret_cast<void*(*)(void*)>(dimension)(player);
    if (!currentDimension) throw Error("entity_observer_unavailable", "当前维度不可用");
    std::vector<EntityBounds> result;
    const std::optional<Location> local = actorLocation(player);
    if (local) result.push_back({
        {local->shape.lower.x, local->shape.lower.y, local->shape.lower.z},
        {local->shape.upper.x, local->shape.upper.y, local->shape.upper.z}
    });
    visitRemoteActors(player, currentDimension, [&](void* actor) {
        const std::optional<Location> location = actorLocation(actor);
        if (location) result.push_back({
            {location->shape.lower.x, location->shape.lower.y, location->shape.lower.z},
            {location->shape.upper.x, location->shape.upper.y, location->shape.upper.z}
        });
        return true;
    });
    return result;
}

}
