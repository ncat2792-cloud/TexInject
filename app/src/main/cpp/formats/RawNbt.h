#pragma once

#include "core/Json.h"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace infinite::formats {

struct CommandBlockNbt {
    uint16_t mode;
    uint8_t flags;
    int32_t tickDelay;
    std::string command, lastOutput, name, filteredName;
};

struct BlockEntityNbt {
    std::array<int32_t, 3> position;
    std::string identifier, entityJson;
    std::optional<CommandBlockNbt> command{};
};

std::string encodeBedrockBlockEntityNbt(const cJSON& entityJson);
std::string encodeSpongeBlockEntities(std::span<const BlockEntityNbt> entities);
std::string encodeLitematicTileEntities(std::span<const BlockEntityNbt> entities);

}
