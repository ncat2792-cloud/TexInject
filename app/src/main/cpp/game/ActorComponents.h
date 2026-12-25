#pragma once

#include "EngineTypes.h"
#include "generated/Layout.h"
#include <cstddef>
#include <limits>
#include <optional>
#include <string>

namespace infinite::game {

struct ActorComponent {
    const void* storage;
    uint32_t dense;
};

inline bool canonicalIdentifier(std::string_view name, size_t maximumBytes) {
    const size_t separator = name.find(':');
    if (separator == 0 || separator == name.npos || separator + 1 == name.size() ||
        name.size() > maximumBytes) return false;
    for (size_t index = 0; index < name.size(); ++index) {
        const char character = name[index];
        const bool letter = character >= 'a' && character <= 'z';
        const bool digit = character >= '0' && character <= '9';
        if (letter || digit || character == '_' || character == '-' || character == '.') continue;
        if (index == separator && character == ':') continue;
        if (index > separator && character == '/') continue;
        return false;
    }
    return true;
}

// Membership includes the entity version. A recycled entity index has no component.
inline std::optional<ActorComponent> actorComponent(const void* registry, uint32_t entity, uint32_t hash) {
    if (!registry) return {};
    const auto* buckets = field<const size_t*>(registry, abi::ActorRegistry_bucketsOffset);
    const auto* end = field<const size_t*>(registry, abi::ActorRegistry_bucketsEndOffset);
    if (buckets == end) return {};
    const auto* records = field<const unsigned char*>(registry, abi::ActorRegistry_recordsOffset);
    auto index = buckets[hash & (end - buckets - 1)];
    while (index != SIZE_MAX) {
        const auto* record = records + index * abi::ActorRegistry_recordBytes;
        if (field<uint32_t>(record, abi::ActorRegistry_recordHashOffset) == hash) {
            const auto* storage = field<const void*>(record, abi::ActorRegistry_recordStorageOffset);
            if (!storage) return {};
            const auto* pages = field<const uint32_t* const*>(storage, abi::ActorStorage_sparseOffset);
            const auto* pagesEnd = field<const uint32_t* const*>(storage, abi::ActorStorage_sparseEndOffset);
            if (pages == pagesEnd) return {};
            const auto page = (entity >> abi::ActorStorage_pageShift) & abi::ActorStorage_pageMask;
            if (page >= static_cast<size_t>(pagesEnd - pages) || !pages[page]) return {};
            const auto entry = pages[page][entity & abi::ActorStorage_entryMask];
            if ((entry ^ (entity & abi::ActorStorage_versionMask)) >= abi::ActorStorage_entityMask) return {};
            return ActorComponent{storage, entry & abi::ActorStorage_entityMask};
        }
        index = field<size_t>(record, 0);
    }
    return {};
}

inline std::optional<ActorComponent> actorComponent(const void* actor, uint32_t hash) {
    return actorComponent(field<const void*>(actor, abi::Actor_registryOffset),
        field<uint32_t>(actor, abi::Actor_entityOffset), hash);
}

inline bool hasActorComponent(const void* actor, uint32_t hash) {
    return actorComponent(actor, hash).has_value();
}

inline const void* actorComponentData(const ActorComponent& component, size_t stride) {
    const auto pages = field<const unsigned char* const*>(component.storage, abi::ActorStorage_denseOffset);
    return pages[component.dense >> abi::ActorStorage_densePageShift] +
        (component.dense & abi::ActorStorage_denseEntryMask) * stride;
}

inline std::string actorIdentifier(const void* actor) {
    const std::optional<ActorComponent> definition = actorComponent(actor, abi::ActorComponent_definitionHash);
    if (!definition) return {};
    const void* data = actorComponentData(*definition, abi::ActorDefinition_recordBytes);
    const unsigned char* bytes = static_cast<const unsigned char*>(data);
    const std::string_view name = stringView(bytes + abi::AutoBreed_definitionNameOffset);
    constexpr size_t maxActorName = 63;
    if (!canonicalIdentifier(name, maxActorName)) return {};
    return std::string(name);
}

inline uint64_t actorUidHash(int64_t uid) {
    constexpr uint64_t salt = 0x9e3779b9U;
    const auto upper = uint64_t(int64_t(int32_t(uint64_t(uid) >> 32))) + salt;
    return ((upper << 6) + uint32_t(uid) + (upper >> 2) + salt) ^ upper;
}

namespace actorMap {

inline constexpr size_t bucketsOffset = 0;
inline constexpr size_t bucketCountOffset = 8;
inline constexpr size_t nextOffset = 0;
inline constexpr size_t hashOffset = 8;
inline constexpr size_t uidOffset = 16;
inline constexpr size_t registryOffset = 24;
inline constexpr size_t weakControlOffset = 32;
inline constexpr size_t entityOffset = 40;
inline constexpr uint64_t remoteKeyBase = uint64_t{1} << std::numeric_limits<uint32_t>::digits;

inline const unsigned char* data(const void* dimension) {
    return static_cast<const unsigned char*>(dimension) + abi::Dimension_uidMapOffset;
}

inline void* actorFromContext(uint32_t entity, const void* registry, const void* level) {
    const std::optional<ActorComponent> owner = actorComponent(registry, entity, abi::ActorComponent_ownerHash);
    if (!owner) return nullptr;
    void* value = field<void*>(actorComponentData(*owner, sizeof(void*)), 0);
    if (!value || field<const void*>(value, abi::Actor_registryOffset) != registry ||
        field<uint32_t>(value, abi::Actor_entityOffset) != entity ||
        field<const void*>(value, abi::Actor_levelOffset) != level ||
        field<uint8_t>(value, abi::Actor_removedOffset)) return nullptr;
    return value;
}

inline void* actor(const void* node, const void* registry, const void* level) {
    const uintptr_t weakRegistry = field<uintptr_t>(node, registryOffset);
    if (!field<const void*>(node, weakControlOffset) ||
        weakRegistry + abi::ActorRegistry_weakContextOffset != reinterpret_cast<uintptr_t>(registry)) return nullptr;
    return actorFromContext(field<uint32_t>(node, entityOffset), registry, level);
}

inline size_t bucket(size_t count, uint64_t hash) {
    return (count & (count - 1)) ? hash % count : hash & (count - 1);
}

inline uint64_t remoteKey(const void* actor) {
    return remoteKeyBase + field<uint32_t>(actor, abi::Actor_entityOffset);
}

inline bool isRemoteKey(uint64_t key) {
    return key >= remoteKeyBase && key - remoteKeyBase <= UINT32_MAX;
}

}

// The UID map and component registry are borrowed on the game thread.
inline void* actorByUid(const void* player, const void* dimension, int64_t uid) {
    const unsigned char* map = actorMap::data(dimension);
    const size_t count = field<size_t>(map, actorMap::bucketCountOffset);
    if (!count) return nullptr;
    const uint64_t hash = actorUidHash(uid);
    const size_t bucket = actorMap::bucket(count, hash);
    const void* const* buckets = field<const void* const*>(map, actorMap::bucketsOffset);
    const void* previous = buckets[bucket];
    if (!previous) return nullptr;
    for (const void* node = field<const void*>(previous, actorMap::nextOffset); node;
        node = field<const void*>(node, actorMap::nextOffset)) {
        const uint64_t storedHash = field<uint64_t>(node, actorMap::hashOffset);
        if (actorMap::bucket(count, storedHash) != bucket) break;
        if (storedHash != hash || field<int64_t>(node, actorMap::uidOffset) != uid) continue;
        const void* registry = field<const void*>(player, abi::Actor_registryOffset);
        const void* level = field<const void*>(dimension, abi::Dimension_levelOffset);
        return actorMap::actor(node, registry, level);
    }
    return nullptr;
}

}
