#pragma once

#include "core/Json.h"

namespace infinite {

// These operations inspect the caller's delivered snapshot without touching engine objects.
class InventorySnapshot {
public:
    static bool validIdentifier(std::string_view id);
    static bool supports(std::string_view operation);
    static Json query(std::string_view operation, const cJSON* arguments);
};

}
