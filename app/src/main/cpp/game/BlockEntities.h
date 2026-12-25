#pragma once

#include "Signatures.h"
#include "core/Json.h"
#include "services/ChestDiscovery.h"
#include <array>

namespace infinite::game {

class BlockEntities {
public:
    void install(Signatures& signatures);
    bool ready() const { return installed; }
    void append(cJSON* cell, void* source, int32_t x, int32_t y, int32_t z, bool preserveNbt) const;
    std::optional<chest::Pair> chestPair(void* source, chest::Position position) const;

private:
    bool installed = false;
    uintptr_t lookup = 0, construct = 0, destroy = 0;
    uintptr_t chestTable = 0, chestSave = 0;
    std::array<uintptr_t, 12> tags{};
    std::array<uintptr_t, 33> tables{}, saves{};
};

}
