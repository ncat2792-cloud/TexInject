#pragma once

#include "core/Json.h"
#include <array>
#include <optional>
#include <string_view>

namespace infinite {

class BlockQueries {
public:
    static constexpr std::array<const char*, 14> properties{{
        "extinguished", "lit", "candles", "anchorCharge", "honeyLevel", "composterLevel", "hanging",
        "dripstoneThickness", "liquidDepth", "endPortalEye", "trialSpawnerState", "vaultState", "poweredBit", "torchFacing"
    }};
    static int property(std::string_view name);
    static bool supports(std::string_view name);
    static bool validArguments(std::string_view name, const cJSON* args);
    static std::optional<uint64_t> revision(std::string_view text);
};

}
