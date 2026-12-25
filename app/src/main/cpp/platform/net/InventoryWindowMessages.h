#pragma once

#include <cstdint>
#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace infinite::net {

inline constexpr uint32_t containerOpenPacket = 0x2e, containerClosePacket = 0x2f;
inline constexpr uint32_t inventoryContentPacket = 0x31, inventorySlotPacket = 0x32;
inline constexpr uint8_t playerInventoryWindowType = 0xff;
struct InventoryWindowOpen {
    uint8_t id;
    bool playerInventory;
    uint8_t type;
    std::array<int32_t, 3> position;
};
InventoryWindowOpen readInventoryWindowOpen(std::string_view body);
uint8_t readInventoryWindowClose(std::string_view body);
bool isPlayerInventoryContent(std::string_view body);
std::optional<uint16_t> readContainerContent(std::string_view body, uint8_t window);
bool capturePlayerInventoryContent(std::string_view body, std::array<std::string, 36>& items, std::string& slotContext);
bool capturePlayerInventorySlot(std::string_view body, uint16_t& slotOut, std::string& itemBytes, std::string& slotContext);
bool extractPlayerSlotParts(std::string_view payload, uint16_t expectedSlot, std::string& slotContext, std::string& itemBytes);
std::optional<std::string> buildPatchedPlayerSlotPacket(uint16_t targetSlot, std::string_view slotContext,
    std::string_view templateItem, uint16_t count, int32_t networkId);
std::optional<std::string> buildPatchedContainerSlotPacket(uint8_t windowId, uint16_t targetSlot,
    std::string_view slotContext, std::string_view templateItem, uint16_t count, int32_t networkId);

}
