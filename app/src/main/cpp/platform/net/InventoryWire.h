#pragma once

#include "core/Json.h"
#include "infinite_rust.h"

namespace infinite::net {

struct SlotMetadata {
    int32_t numericId, networkId = 0;
    uint32_t count = 0, aux = 0;
    bool network = false;
};

inline bool validItemText(std::string_view text) {
    for (unsigned char byte : text) {
        if (byte < ' ' || byte == 0x7f) return false;
    }
    return validUtf8(text);
}

class InventoryWire {
public:
    explicit InventoryWire(std::string_view bytes) : bytes(bytes) {}
    bool empty() const { return bytes.empty(); }
    std::string_view remaining() const { return bytes; }
    uint8_t byte() {
        if (bytes.empty()) invalid();
        const uint8_t next = static_cast<uint8_t>(bytes.front());
        bytes.remove_prefix(1);
        return next;
    }
    std::string_view take(size_t length) {
        if (length > bytes.size()) invalid();
        const std::string_view part = bytes.substr(0, length);
        bytes.remove_prefix(length);
        return part;
    }
    void skip(size_t length) { take(length); }
    uint32_t little(unsigned width) {
        constexpr unsigned bitsPerByte = 8;
        uint32_t result = 0;
        for (unsigned index = 0; index < width; ++index) {
            const uint32_t part = byte();
            result |= part << (index * bitsPerByte);
        }
        return result;
    }
    uint64_t varint(unsigned width) {
        constexpr unsigned groupBits = 7;
        constexpr uint8_t more = 0x80;
        constexpr uint8_t payload = 0x7f;
        uint64_t result = 0;
        for (unsigned shift = 0; shift < width; shift += groupBits) {
            const uint8_t group = byte();
            const uint64_t part = group & payload;
            if (width - shift < groupBits && part >= (1U << (width - shift))) invalid();
            result |= part << shift;
            if (!(group & more)) return result;
        }
        invalid();
    }
    uint32_t number() { return static_cast<uint32_t>(varint(32)); }
    int32_t signedNumber() {
        const uint32_t value = number();
        const int32_t magnitude = static_cast<int32_t>(value >> 1);
        if (value & 1U) return -1 - magnitude;
        return magnitude;
    }
    SlotMetadata item(cJSON* restrictions = nullptr, std::string* identity = nullptr) {
        const std::string_view start = bytes;
        SlotMetadata result{signedNumber()};
        if (!result.numericId) return result;
        const size_t idBytes = start.size() - bytes.size();
        result.count = little(sizeof(uint16_t));
        const std::string_view auxStart = bytes;
        result.aux = number();
        const size_t auxBytes = auxStart.size() - bytes.size();
        const uint8_t hasNetwork = byte();
        if (!result.count || result.aux > UINT16_MAX || hasNetwork > 1) invalid();
        result.network = hasNetwork;
        if (result.network) result.networkId = signedNumber();
        const std::string_view suffix = bytes;
        signedNumber(); // Block runtime ID.
        const uint32_t length = number();
        if (length > maximumUserData) invalid();
        const std::string_view extra = take(length);
        if (restrictions) InventoryWire(extra).restrictions(*restrictions);
        if (identity) {
            identity->assign(start.substr(0, idBytes));
            identity->append(auxStart.substr(0, auxBytes));
            identity->append(suffix.substr(0, suffix.size() - bytes.size()));
        }
        return result;
    }
    struct Container { uint8_t name; bool dynamic; };
    Container containerName() {
        const uint8_t name = byte();
        const uint8_t dynamic = byte();
        if (dynamic > 1) invalid();
        if (dynamic) skip(sizeof(uint32_t));
        return {name, dynamic == 1};
    }
    Container container() {
        const Container name = containerName();
        item(); // FullContainerName is followed by the storage stack.
        return name;
    }
    SlotMetadata changedItem(cJSON* restrictions = nullptr, std::string* identity = nullptr) {
        // 3.10.5 also emits the two presence flags before the new stack.
        InventoryWire optional = *this;
        try {
            const uint8_t named = optional.byte();
            if (named > 1) invalid();
            if (named) optional.containerName();
            const uint8_t stored = optional.byte();
            if (stored > 1) invalid();
            if (stored) optional.item();
            InventoryWire itemStart = optional;
            const SlotMetadata probe = optional.item();
            if (optional.empty()) {
                *this = optional;
                return restrictions || identity ? itemStart.item(restrictions, identity) : probe;
            }
        } catch (const Error& error) {
            if (error.code != "inventory_wire") throw;
        }
        container();
        const SlotMetadata result = item(restrictions, identity);
        if (!empty()) invalid();
        return result;
    }
    SlotMetadata slot(int index, cJSON* restrictions, std::string* identity = nullptr) {
        if (number() != 0 || number() != static_cast<uint32_t>(index)) invalid();
        const SlotMetadata result = changedItem(restrictions, identity);
        if (result.count > UINT8_MAX) invalid();
        return result;
    }
    [[noreturn]] static void invalid() { throw Error("inventory_wire", "原生物品序列化格式已变化"); }

private:
    static constexpr uint32_t maximumUserData = 5 * 1024 * 1024;
    void restrictions(cJSON& result) {
        struct Guard {
            IrItemRestrictions raw{};
            ~Guard() { ir_item_restrictions_free(&raw); }
        } guard;
        IrError err{};
        if (!ir_item_restrictions_parse(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(),
                                          &guard.raw, &err))
            throw Error(err.code, err.message);
        const auto append = [&](const char* key, const IrRestrictionList& src) {
            cJSON* list = cJSON_AddArrayToObject(&result, key);
            for (size_t i = 0; i < src.items_len; ++i) {
                const IrBytes& item = src.items_ptr[i];
                const std::string text(reinterpret_cast<const char*>(item.ptr), item.len);
                cJSON_AddItemToArray(list, cJSON_CreateString(text.c_str()));
            }
        };
        append("canPlaceOn", guard.raw.can_place_on);
        append("canDestroy", guard.raw.can_destroy);
        bytes = {};
    }
    std::string_view bytes;
};

}
