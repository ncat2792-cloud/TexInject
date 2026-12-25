#pragma once

#include "Signatures.h"
#include "EngineTypes.h"
#include "core/Json.h"
#include "services/BlockQueries.h"
#include <optional>

namespace infinite::game {

class BlockStates {
public:
    static constexpr size_t count = 14;
    static const char* name(size_t property) { return BlockQueries::properties[property]; }
    static bool boolean(size_t property);
    void install(Signatures& signatures);
    bool ready() const { return installed; }
    std::optional<int32_t> read(const void* block, size_t property) const;

private:
    bool installed = false;
};

}
