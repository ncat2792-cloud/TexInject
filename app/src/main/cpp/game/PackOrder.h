#pragma once

#include "EngineTypes.h"
#include <optional>
#include <string>
#include <vector>

namespace infinite::game {

std::string normalizePackPath(std::string_view path);

struct PackIdentity {
    EngineUuid uuid;
    std::string path;
    bool operator==(const PackIdentity& other) const {
        return uuid == other.uuid && normalizePackPath(path) == normalizePackPath(other.path);
    }
};

struct PackEntry {
    uintptr_t entry;
    void* pack;
    int32_t subpack;
    std::optional<PackIdentity> identity;
};

struct PackOrder {
    std::vector<uintptr_t> base, global;
};

// Entry addresses remain borrowed by the synchronous native composer.
std::optional<PackOrder> arrangePacks(const std::vector<PackIdentity>& enabled,
    const std::vector<PackIdentity>& managed, const std::vector<PackEntry>& base,
    const std::vector<PackEntry>& global);
const char* packSource(std::string_view path, std::string_view dataRoot);

}
