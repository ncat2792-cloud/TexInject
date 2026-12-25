#pragma once

#include "EngineTypes.h"
#include "generated/Layout.h"
#include <string>

namespace infinite::game {

inline std::string_view blockName(const void* legacy) {
    const unsigned char* bytes = static_cast<const unsigned char*>(legacy);
    return stringView(bytes + abi::PlayerEnvironment_blockName);
}

inline bool skipSurface(std::string_view name, int32_t legacyId) {
    const size_t separator = name.find(':');
    if (separator != name.npos) name.remove_prefix(separator + 1);
    const auto contains = [&](std::string_view part) { return name.find(part) != name.npos; };
    if (name == "air" || name == "cave_air" || name == "void_air" || name == "barrier" ||
        name == "structure_void" || name == "light_block" || name == "light" || name == "moving_block") return true;
    if (name == "water" || name == "flowing_water" || name == "bubble_column" || name == "lava" ||
        name == "flowing_lava" || contains("leaves")) return false;
    if (name == "grass" && legacyId == 2) return false;
    return name == "grass" || name == "short_grass" || name == "tallgrass" || name == "tall_grass" ||
        name == "fern" || name == "large_fern" || name == "deadbush" || name == "dead_bush" || name == "seagrass" ||
        contains("vine") || contains("flower") || contains("sapling") || contains("torch") || contains("rail") || contains("kelp");
}

inline std::string blockIdentifier(const void* legacy) {
    std::string identifier(blockName(legacy));
    if (identifier.find(':') == identifier.npos) identifier.insert(0, "minecraft:");
    return identifier;
}

inline int32_t blockLegacyId(const void* legacy) {
    constexpr uint16_t maximumVanillaId = 255;
    constexpr uint16_t signBit = 0x8000;
    constexpr int32_t legacyIdRange = 0x10000;
    const uint16_t raw = field<uint16_t>(legacy, abi::PlayerEnvironment_blockId);
    if (raw <= maximumVanillaId) return raw;
    const uint16_t encoded = static_cast<uint16_t>(maximumVanillaId - int32_t(raw));
    if (encoded < signBit) return encoded;
    return int32_t(encoded) - legacyIdRange;
}

}
