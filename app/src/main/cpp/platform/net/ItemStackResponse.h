#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace infinite::net {

inline constexpr uint32_t itemStackResponsePacket = 0x94;

enum class StackContainer : uint8_t { AnvilInput = 0, Chest = 7, Hotbar = 29, Inventory = 30 };

struct StackAddress {
    StackContainer container;
    uint8_t slot;
    bool operator==(const StackAddress&) const = default;
};

struct ItemStackResponse {
    enum class Status { Accepted, Rejected, Uncertain };
    struct Stack {
        int32_t id;
        uint8_t count;
        bool operator==(const Stack&) const = default;
    };
    Status status;
    std::array<Stack, 2> stacks{};
};

// Decode the body of a server response for one locally issued request.
std::optional<ItemStackResponse> readItemStackResponse(std::string_view body, int32_t request,
    const std::array<StackAddress, 2>& addresses);

}
