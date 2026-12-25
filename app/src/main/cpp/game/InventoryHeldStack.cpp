#include "InventoryReader.h"
#include "ActorComponents.h"
#include "EngineTypes.h"
#include "NativeTag.h"
#include "generated/Layout.h"
#include "platform/net/InventoryWire.h"
#include "platform/net/InventoryWindowMessages.h"
#include <array>
#include <bit>
#include <cassert>

namespace infinite::game {
namespace {
constexpr size_t maxIdentityDepth = 32;

struct NativeOwner {
    void* object;
    uintptr_t destructor;
    ~NativeOwner() { reinterpret_cast<void(*)(void*)>(destructor)(object); }
    NativeOwner(void* object, uintptr_t destructor) : object(object), destructor(destructor) {}
    NativeOwner(const NativeOwner&) = delete;
    NativeOwner& operator=(const NativeOwner&) = delete;
};

void appendTagIdentity(const NativeTag& tag, std::string& out, size_t depth) {
    if (!tag.value || depth >= maxIdentityDepth) { out += ';'; return; }
    for (size_t type = 1; type < tag.tables.size(); ++type) {
        if (!tag.tables[type] || !tag.is(type)) continue;
        out.push_back(static_cast<char>('0' + type));
        out.push_back(':');
        if (type <= 4) {
            if (const std::optional<int64_t> value = tag.integer()) out += std::to_string(*value);
        } else if (type == 5) {
            out += std::to_string(std::bit_cast<uint32_t>(field<float>(tag.value, abi::NativeTag_payload)));
        } else if (type == 6) {
            out += std::to_string(std::bit_cast<uint64_t>(field<double>(tag.value, abi::NativeTag_payload)));
        } else if (type == 7) {
            const std::string_view bytes = tag.byteArray();
            out += std::to_string(bytes.size());
            out.push_back(':');
            out.append(bytes);
        } else if (type == 8) {
            if (const std::optional<std::string_view> value = tag.text()) {
                out += std::to_string(value->size());
                out.push_back(':');
                out.append(*value);
            }
        } else if (type == 9) {
            const size_t count = tag.size();
            out += std::to_string(count);
            out.push_back('[');
            for (size_t i = 0; i < count; ++i) appendTagIdentity(tag.element(i), out, depth + 1);
            out.push_back(']');
        } else if (type == 10) {
            out.push_back('{');
            for (const auto& [name, child] : tag.members()) {
                out += std::to_string(name.size());
                out.push_back(':');
                out.append(name);
                out.push_back('=');
                appendTagIdentity(NativeTag{child, tag.tables}, out, depth + 1);
            }
            out.push_back('}');
        } else if (type == 11) {
            const size_t count = tag.size();
            out += std::to_string(count);
            out.push_back('[');
            for (size_t i = 0; i < count; ++i) {
                out += std::to_string(tag.intArrayElement(i));
                out.push_back(',');
            }
            out.push_back(']');
        }
        out.push_back(';');
        return;
    }
    out += "?;";
}
}

net::SlotMetadata InventoryReader::metadata(const void* stack, int index, cJSON* restrictions, std::string* identity) const {
    alignas(8) std::array<unsigned char, abi::InventoryRead_packetBytes> packet{};
    alignas(8) std::array<unsigned char, abi::InventoryRead_streamBytes> stream{};
    reinterpret_cast<void(*)(void*, int8_t, uint32_t, const void*)>(slotConstructor)(packet.data(), 0, index, stack);
    NativeOwner packetOwner(packet.data(), slotDestructor);
    reinterpret_cast<void(*)(void*)>(streamConstructor)(stream.data());
    NativeOwner streamOwner(stream.data(), streamDestructor);
    reinterpret_cast<void(*)(void*, void*)>(slotWrite)(packet.data(), stream.data());
    net::InventoryWire wire(stringView(stream.data() + abi::InventoryRead_streamStringOffset));
    net::SlotMetadata result = wire.slot(index, restrictions, identity);
    if (result.numericId != 0) return result;
    // Outside Level::tick on 3.10.5, thread-local ItemRegistry is unbound so slotWrite serializes
    // numericId=0 even though slotConstructor already populated count and ItemStackNetIdVariant.
    constexpr size_t descriptorOffset = 0x98;
    constexpr size_t stackSizeOffset = descriptorOffset + 0x14;
    constexpr size_t netIdValueOffset = descriptorOffset + 0x18;
    constexpr size_t netIdTagOffset = descriptorOffset + 0x28;
    constexpr size_t itemAuxOffset = 0x20;
    const uint16_t count = field<uint16_t>(packet.data(), stackSizeOffset);
    if (restrictions || count == 0 || count > UINT8_MAX) net::InventoryWire::invalid();
    result.count = count;
    result.aux = field<uint16_t>(stack, itemAuxOffset);
    const int32_t netTag = field<int32_t>(packet.data(), netIdTagOffset);
    const int32_t netValue = field<int32_t>(packet.data(), netIdValueOffset);
    if (netTag == 0 && netValue > 0) {
        result.network = true;
        result.networkId = netValue;
    }
    if (identity) {
        identity->clear();
        if (const std::optional<std::string_view> name = itemId(stack)) {
            identity->append(*name);
            identity->push_back('#');
            identity->append(std::to_string(result.aux));
            identity->push_back('#');
        }
        const void* tag = field<const void*>(stack, abi::InventoryInspection_stackTag);
        if (tag) appendTagIdentity(NativeTag{tag, tagTables}, *identity, 0);
    }
    return result;
}

uint8_t InventoryReader::selectedHotbar(void* player) const {
    return static_cast<uint8_t>(selectedIndex(inventoryComponent(player)));
}

bool InventoryReader::selectedItemIs(void* player, std::string_view identifier) const {
    void* component = inventoryComponent(player);
    void* container = field<void*>(component, abi::InventoryRead_containerOffset);
    return itemId(slot(container, selectedIndex(component))) == identifier;
}

bool InventoryReader::selectedItemMatches(void* player, bool (*matches)(std::string_view)) const {
    void* component = inventoryComponent(player);
    void* container = field<void*>(component, abi::InventoryRead_containerOffset);
    const std::optional<std::string_view> name = itemId(slot(container, selectedIndex(component)));
    return name && matches(*name);
}

void InventoryReader::forEachLightSlot(
    void* player, const std::function<void(std::string_view, bool armor)>& visit) const {
    void* component = inventoryComponent(player);
    void* container = field<void*>(component, abi::InventoryRead_containerOffset);
    if (const std::optional<std::string_view> held = itemId(slot(container, selectedIndex(component))))
        visit(*held, false);
    const std::optional<ActorComponent> equipment = actorComponent(player, abi::InventoryRead_equipmentHash);
    if (!equipment) return;
    const void* row = actorComponentData(*equipment, 16);
    if (void* hands = field<void*>(row, 0)) {
        if (const std::optional<std::string_view> offhand = itemId(slot(hands, 1))) visit(*offhand, false);
    }
    if (void* armor = field<void*>(row, 8)) {
        for (int index = 0; index < 4; ++index) {
            if (const std::optional<std::string_view> piece = itemId(slot(armor, index))) visit(*piece, true);
        }
    }
}

std::optional<InventoryReader::SelectedStack> InventoryReader::selectedStack(
    void* player, bool (*supports)(std::string_view)) const {
    void* component = inventoryComponent(player);
    void* container = field<void*>(component, abi::InventoryRead_containerOffset);
    const int32_t index = selectedIndex(component);
    const void* held = slot(container, index);
    const std::optional<std::string_view> name = itemId(held);
    if (!name || !supports(*name)) return std::nullopt;
    return SelectedStack{std::string(*name), index, metadata(held, index, nullptr).networkId, maximumUseTicks(held)};
}

std::optional<InventoryTransactions::Slot> InventoryReader::transactionSlot(
    void* player, InventoryTransactions::Position position) const {
    assert(position.container == InventoryTransactions::Position::playerInventory &&
        position.slot < InventoryTransactions::Position::playerSlots);
    void* component = inventoryComponent(player);
    void* container = field<void*>(component, abi::InventoryRead_containerOffset);
    return transactionStack(slot(container, position.slot), position);
}

std::optional<InventoryTransactions::Slot> InventoryReader::transactionStack(
    const void* stack, InventoryTransactions::Position position) const {
    if (!itemId(stack)) return InventoryTransactions::Slot{position, 0, 0};
    const net::SlotMetadata data = metadata(stack, position.slot, nullptr);
    if (!data.network || data.networkId <= 0) return std::nullopt;
    return InventoryTransactions::Slot{position, data.networkId, static_cast<uint16_t>(data.count)};
}

std::string_view InventoryReader::transferError(void* player, const InventoryTransactions::Transfer& transfer) const {
    using Transactions = InventoryTransactions;
    assert(inspectionReady());
    assert(transfer.source.position.container == Transactions::Position::playerInventory);
    assert(transfer.destination.position.container == Transactions::Position::playerInventory);
    void* component = inventoryComponent(player);
    void* container = field<void*>(component, abi::InventoryRead_containerOffset);
    const void* source = slot(container, transfer.source.position.slot);
    const void* destination = slot(container, transfer.destination.position.slot);
    if ((transfer.kind == Transactions::Transfer::Kind::WholeMove || transfer.kind == Transactions::Transfer::Kind::Swap) &&
        selectedIndex(component) == transfer.destination.position.slot) return "destination_selected";
    if (transfer.kind == Transactions::Transfer::Kind::Refill &&
        selectedIndex(component) != transfer.destination.position.slot) return "selection_changed";
    return transferError(source, destination, transfer);
}

std::string_view InventoryReader::transferError(const void* source, const void* destination,
    const InventoryTransactions::Transfer& transfer) const {
    assert(inspectionReady());
    if (transactionStack(source, transfer.source.position) != transfer.source) return "source_changed";
    if (transactionStack(destination, transfer.destination.position) != transfer.destination) return "destination_changed";
    if (transfer.kind == InventoryTransactions::Transfer::Kind::Swap) return {};

    const bool occupied = transfer.destination.count != 0;
    if (occupied && !reinterpret_cast<bool(*)(const void*, const void*)>(canStack)(destination, source)) return "incompatible_stacks";
    const void* limited = source;
    if (occupied) limited = destination;
    const uint8_t limit = reinterpret_cast<uint8_t(*)(const void*)>(stackLimit)(limited);
    if (limit == 0) return "stack_limit_unavailable";
    if (transfer.destination.count + transfer.quantity > limit) return "destination_full";
    return {};
}

HotbarRefill::Snapshot InventoryReader::refillSnapshot(void* player,
    std::optional<std::string_view> watchedItemId) const {
    void* component = inventoryComponent(player);
    void* container = field<void*>(component, abi::InventoryRead_containerOffset);
    const uint8_t selected = static_cast<uint8_t>(selectedIndex(component));
    HotbarRefill::Snapshot result{selected};
    // Filter 36 slots by O(1) itemId first so unrelated slots skip full packet+NBT serialization.
    const std::optional<std::string_view> selectedId = itemId(slot(container, selected));
    const std::optional<std::string_view> targetId = selectedId ? selectedId : watchedItemId;
    if (!targetId) return result;
    for (uint16_t index = 0; index < result.slots.size(); ++index) {
        const void* stack = slot(container, index);
        const std::optional<std::string_view> id = itemId(stack);
        if (!id || *id != *targetId) continue;
        HotbarRefill::Item& row = result.slots[index];
        const net::SlotMetadata data = metadata(stack, index, nullptr, &row.identity);
        row.runtimeId = data.numericId;
        row.aux = static_cast<uint16_t>(data.aux);
        row.networkId = data.networkId;
        row.count = static_cast<uint16_t>(data.count);
        row.itemId.assign(*id);
    }
    return result;
}

bool InventoryReader::serializePlayerSlot(void* player, uint16_t index, std::string& slotContext, std::string& itemBytes) const {
    assert(index < InventoryTransactions::Position::playerSlots);
    void* component = inventoryComponent(player);
    void* container = field<void*>(component, abi::InventoryRead_containerOffset);
    const void* stack = slot(container, index);
    const bool occupied = itemId(stack).has_value();
    alignas(8) std::array<unsigned char, abi::InventoryRead_packetBytes> packet{};
    alignas(8) std::array<unsigned char, abi::InventoryRead_streamBytes> stream{};
    reinterpret_cast<void(*)(void*, int8_t, uint32_t, const void*)>(slotConstructor)(packet.data(), 0, index, stack);
    NativeOwner packetOwner(packet.data(), slotDestructor);
    reinterpret_cast<void(*)(void*)>(streamConstructor)(stream.data());
    NativeOwner streamOwner(stream.data(), streamDestructor);
    reinterpret_cast<void(*)(void*, void*)>(slotWrite)(packet.data(), stream.data());
    const std::string_view payload = stringView(stream.data() + abi::InventoryRead_streamStringOffset);
    std::string parsedContext, parsedItem;
    if (!net::extractPlayerSlotParts(payload, index, parsedContext, parsedItem)) return false;
    const net::SlotMetadata decoded = net::InventoryWire(parsedItem).item();
    if (occupied && decoded.numericId == 0) {
        if (slotContext.empty()) slotContext = std::move(parsedContext);
        return false;
    }
    slotContext = std::move(parsedContext);
    itemBytes = std::move(parsedItem);
    return true;
}

std::optional<InventoryReader::MapStackInfo> InventoryReader::stackMapInfo(const void* stack) const {
    if (!stack || !inspectionReady()) return std::nullopt;
    const std::optional<std::string_view> rawId = itemId(stack);
    if (!rawId) return std::nullopt;
    std::string_view type = *rawId;
    if (type.starts_with("minecraft:")) type.remove_prefix(10);
    if (type != "filled_map" && type != "locator_map" && type != "map") return std::nullopt;
    const NativeTag root{field<const void*>(stack, abi::InventoryInspection_stackTag), tagTables};
    const std::optional<int64_t> id = root.member("map_uuid").integer();
    const std::optional<std::string_view> custom = root.member("display").member("Name").text();
    MapStackInfo info;
    if (id && *id != -1) info.mapUuid = *id;
    if (custom) info.displayName.assign(*custom);
    return info;
}

std::optional<int> InventoryReader::findRenamedMapSlot(void* player, int64_t expectedMapUuid,
    std::string_view expectedName) const {
    void* component = inventoryComponent(player);
    void* container = field<void*>(component, abi::InventoryRead_containerOffset);
    for (int index = 0; index < static_cast<int>(InventoryTransactions::Position::playerSlots); ++index) {
        const std::optional<MapStackInfo> info = stackMapInfo(slot(container, index));
        if (!info || info->displayName != expectedName) continue;
        if (expectedMapUuid != -1 && info->mapUuid != expectedMapUuid) continue;
        return index;
    }
    return std::nullopt;
}

}
