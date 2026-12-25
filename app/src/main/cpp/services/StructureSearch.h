#pragma once

#include "core/Json.h"
#include <optional>

namespace infinite {

struct StructureSearch {
    std::string seed;
    int32_t type;
    int32_t x;
    int32_t z;

    static std::optional<StructureSearch> from(const cJSON* arguments);
    Json result() const;
};

}
