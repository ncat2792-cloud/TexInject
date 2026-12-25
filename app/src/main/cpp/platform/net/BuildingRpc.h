#pragma once

#include <cstdint>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace infinite::net {

inline constexpr uint32_t buildingRpcPacket = 0xc8;
inline constexpr std::string_view buildingUuidPrefix = "infinitecz_build_";
inline constexpr std::string_view buildingSilentUuid = "infinitecz_build_silent";
inline constexpr size_t maximumBuildingCommand = 1024U * 1024U;
inline constexpr size_t maximumBuildingUuid = 256;

std::string buildingCommand(int64_t player, std::string_view command, std::string_view uuid);

struct BuildingReply {
    enum class Kind { Executed, Output, Unavailable };
    Kind kind;
    std::string uuid;
    bool success = false;
    std::string reason;
    bool operator==(const BuildingReply&) const = default;
};

// The shared packet observer has already removed the Bedrock packet header.
std::optional<BuildingReply> readBuildingReply(std::string_view body);

}
