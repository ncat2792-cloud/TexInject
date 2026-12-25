#include "InventoryWindowMessages.h"
#include "core/Json.h"
#include "infinite_rust.h"

namespace infinite::net {

InventoryWindowOpen readInventoryWindowOpen(std::string_view body) {
    IrWindowOpen raw{};
    IrError err{};
    if (!ir_inventory_window_open_parse(reinterpret_cast<const uint8_t*>(body.data()), body.size(), &raw, &err))
        throw Error(err.code, err.message);
    return {raw.id, raw.player_inventory, raw.window_type, {raw.x, raw.y, raw.z}};
}

uint8_t readInventoryWindowClose(std::string_view body) {
    uint8_t id = 0;
    IrError err{};
    if (!ir_inventory_window_close_parse(reinterpret_cast<const uint8_t*>(body.data()), body.size(), &id, &err))
        throw Error(err.code, err.message);
    return id;
}

bool isPlayerInventoryContent(std::string_view body) {
    bool matched = false;
    IrError err{};
    if (!ir_inventory_is_player_content(reinterpret_cast<const uint8_t*>(body.data()), body.size(), &matched, &err))
        throw Error(err.code, err.message);
    return matched;
}

std::optional<uint16_t> readContainerContent(std::string_view body, uint8_t window) {
    bool found = false;
    uint16_t slots = 0;
    IrError err{};
    if (!ir_inventory_read_container_content(
            reinterpret_cast<const uint8_t*>(body.data()), body.size(), window, &found, &slots, &err))
        throw Error(err.code, err.message);
    if (!found) return std::nullopt;
    return slots;
}

bool capturePlayerInventoryContent(std::string_view body, std::array<std::string, 36>& items, std::string& slotContext) {
    bool matched = false;
    IrPlayerContentSpans raw{};
    IrError err{};
    if (!ir_inventory_capture_player_content(
            reinterpret_cast<const uint8_t*>(body.data()), body.size(), &matched, &raw, &err))
        throw Error(err.code, err.message);
    if (!matched) return false;
    for (size_t i = 0; i < items.size(); ++i)
        items[i].assign(body.substr(raw.items[i].offset, raw.items[i].len));
    slotContext.assign(body.substr(raw.slot_context.offset, raw.slot_context.len));
    return true;
}

bool capturePlayerInventorySlot(std::string_view body, uint16_t& slotOut, std::string& itemBytes, std::string& slotContext) {
    bool matched = false;
    IrPlayerSlotSpans raw{};
    IrError err{};
    if (!ir_inventory_capture_player_slot(
            reinterpret_cast<const uint8_t*>(body.data()), body.size(), &matched, &raw, &err))
        throw Error(err.code, err.message);
    if (!matched) return false;
    slotOut = raw.slot;
    itemBytes.assign(body.substr(raw.item.offset, raw.item.len));
    if (raw.has_context) slotContext.assign(body.substr(raw.slot_context.offset, raw.slot_context.len));
    return true;
}

bool extractPlayerSlotParts(std::string_view payload, uint16_t expectedSlot, std::string& slotContext, std::string& itemBytes) {
    bool matched = false;
    IrPlayerSlotSpans raw{};
    IrError err{};
    if (!ir_inventory_extract_player_slot(
            reinterpret_cast<const uint8_t*>(payload.data()), payload.size(), expectedSlot, &matched, &raw, &err))
        throw Error(err.code, err.message);
    if (!matched) return false;
    slotContext.assign(payload.substr(raw.slot_context.offset, raw.slot_context.len));
    itemBytes.assign(payload.substr(raw.item.offset, raw.item.len));
    return true;
}

std::optional<std::string> buildPatchedContainerSlotPacket(uint8_t windowId, uint16_t targetSlot,
    std::string_view slotContext, std::string_view templateItem, uint16_t count, int32_t networkId) {
    bool ok = false;
    IrBytes encoded{};
    ir_inventory_build_patched_slot(
        windowId, targetSlot,
        reinterpret_cast<const uint8_t*>(slotContext.data()), slotContext.size(),
        reinterpret_cast<const uint8_t*>(templateItem.data()), templateItem.size(),
        count, networkId, &ok, &encoded);
    struct Guard {
        IrBytes bytes;
        ~Guard() { ir_bytes_free(bytes); }
    } guard{encoded};
    if (!ok) return std::nullopt;
    return std::string(reinterpret_cast<const char*>(encoded.ptr), encoded.len);
}

std::optional<std::string> buildPatchedPlayerSlotPacket(uint16_t targetSlot, std::string_view slotContext,
    std::string_view templateItem, uint16_t count, int32_t networkId) {
    return buildPatchedContainerSlotPacket(0, targetSlot, slotContext, templateItem, count, networkId);
}

}
