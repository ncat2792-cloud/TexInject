#include "InventoryReader.h"
#include "platform/net/InventoryWire.h"
#include "ActorComponents.h"
#include "BlockData.h"
#include "NativeTag.h"
#include <algorithm>
#include <array>
#include <vector>

namespace infinite::game {

namespace {
using net::InventoryWire;
using net::SlotMetadata;
using net::validItemText;

constexpr int shulkerSlotCount = 27;
constexpr size_t shulkerItemIdLimit = 256;

bool isShulker(std::string_view id) {
    constexpr std::string_view suffix = "shulker_box";
    if (id.size() < suffix.size()) return false;
    id.remove_prefix(id.size() - suffix.size());
    return std::equal(id.begin(), id.end(), suffix.begin(), [](char c, char expected) {
        return c == expected || (c >= 'A' && c <= 'Z' && c + ('a' - 'A') == expected);
    });
}

Json previewResult(const std::string& error, const char* source, int selected, const char* method,
    std::string_view id, const SlotMetadata& data, bool shulker) {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ok", error.empty());
    cJSON_AddBoolToObject(result.get(), "isShulkerBox", shulker);
    setString(result.get(), "source", source);
    cJSON_AddNumberToObject(result.get(), "requestedSlot", -1);
    cJSON_AddNumberToObject(result.get(), "selectedSlot", selected);
    setString(result.get(), "selectionMethod", method);
    cJSON_AddNumberToObject(result.get(), "iconRevision", 0);
    cJSON* outer = cJSON_AddObjectToObject(result.get(), "outer");
    setString(outer, "id", std::string(id));
    cJSON_AddNumberToObject(outer, "count", data.count);
    cJSON_AddNumberToObject(outer, "aux", data.aux);
    cJSON_AddArrayToObject(result.get(), "items");
    setString(result.get(), "error", error);
    return result;
}

[[noreturn]] void invalidShulker() {
    throw Error("invalid_native_user_data", "潜影盒物品标签无效");
}

int shulkerNumber(const NativeTag& entry, std::initializer_list<const char*> keys,
    int minimum, int maximum, int missing) {
    for (const char* key : keys) {
        const NativeTag tag = entry.memberIgnoringCase(key);
        if (!tag.value) continue;
        const std::optional<int64_t> number = tag.integer();
        if (!number || *number < minimum || *number > maximum) invalidShulker();
        return static_cast<int>(*number);
    }
    return missing;
}

std::string shulkerItemId(const NativeTag& entry) {
    for (const char* key : {"Name", "id", "itemName", "newItemName"}) {
        const NativeTag tag = entry.memberIgnoringCase(key);
        const std::optional<std::string_view> text = tag.text();
        if (text && !text->empty()) return std::string(*text);
        const std::optional<int64_t> number = tag.integer();
        if (number) return std::to_string(*number);
    }
    return {};
}

}

void InventoryReader::install(Signatures& signatures) {
    if (ready()) return;
    inventory = signatures.resolve("InventoryRead_getInventory");
    selected = signatures.resolve("InventoryRead_getSelectedState");
    identifier = signatures.resolve("ItemStack_getIdentifierRef");
    signatures.resolve("ItemStack_rendererItem");
    maximumDamage = signatures.resolve("ItemStack_getMaximumDurability");
    useDuration = signatures.resolve("Trajectory_maximumUse");
    damage = signatures.resolve("ItemStack_getDamageValue");
    slotConstructor = signatures.resolve("ScriptPlayerPlace_inventorySlotCtor");
    slotWrite = signatures.resolve("InventoryRead_slotWrite");
    slotDestructor = signatures.resolve("InventoryRead_slotDestroy");
    streamConstructor = signatures.resolve("InventoryRead_streamCtor");
    streamDestructor = signatures.resolve("InventoryRead_streamDestroy");
    signatures.resolve("NativeEquipmentSimpleContainerSlot");
    signatures.resolve("NativeInventoryFillingContainerSlot");
    signatures.resolve("NativeEquipmentPlayerContainerSlot");
    signatures.resolve("NativeEquipmentComponent");
    const auto packetTable = signatures.resolve("InventoryWire_slotTable");
    const auto streamTable = signatures.resolve("InventoryWire_streamTable");
    const auto& image = signatures.image();
    if (image.pointer(packetTable) != slotDestructor || image.pointer(packetTable + 64) != slotWrite ||
        image.pointer(streamTable) != streamDestructor)
        throw Error("game_signature", "背包序列化对象的所有权接口已变化");
    installed.store(true, std::memory_order_release);
}

void InventoryReader::installInspection(Signatures& signatures) {
    if (inspectionReady()) return;
    install(signatures);
    enchantmentPresence = signatures.resolve("ItemStack_hasEnchantmentData");
    useAnimation = signatures.resolve("ItemStack_getUseAnimation");
    stackGlint = signatures.resolve("ItemStack_hasGlint");
    itemGlint = signatures.resolve("Item_hasGlint");
    componentGlint = signatures.resolve("ComponentItem_hasGlint");
    baseRarity = signatures.resolve("Item_getBaseRarity");
    effectiveRarity = signatures.resolve("Item_getEffectiveRarity");
    stackLimit = signatures.resolve("ChestPager_stackLimit");
    canStack = signatures.resolve("ChestPager_canStack");
    isCharged = signatures.resolve("ItemStack_isCharged");
    signatures.resolve("ScriptPlayerPlace_itemDescriptorCtor");
    signatures.resolve("InventoryInspection_blockGetter");
    signatures.resolve("InventoryInspection_runtimeIdGetter");
    signatures.resolve("BlockLegacy_getId");
    signatures.resolve("BlockLegacy_canonicalNameWitness");
    for (const auto& [type, name] : {std::pair{1, "Byte"}, {2, "Short"}, {3, "Int"}, {4, "Int64"},
            {8, "String"}, {9, "List"}, {10, "Compound"}}) {
        const auto key = "NativeTag_" + std::string(name) + "TagTable";
        tagTables[type] = signatures.resolve(key);
        signatures.resolve(key + "Writer");
        signatures.resolve(key + "Type");
    }
    signatures.resolve("NativeTag_CompoundLayout");
    signatures.resolve("NativeTag_ListLayout");
    inspectionInstalled.store(true, std::memory_order_release);
}

const void* InventoryReader::slot(void* container, int index) const {
    const auto* table = field<const uintptr_t*>(container, 0);
    return reinterpret_cast<const void*(*)(void*, int)>(table[abi::InventoryRead_getSlotVirtualSlot])(container, index);
}

std::optional<std::string_view> InventoryReader::itemId(const void* stack) const {
    constexpr size_t itemHolder = 8;
    constexpr size_t nameText = 8;
    const void* holder = field<const void*>(stack, itemHolder);
    if (!holder || !field<const void*>(holder, 0)) return {};
    const void* name = reinterpret_cast<const void*(*)(const void*)>(identifier)(stack);
    return stringView(static_cast<const unsigned char*>(name) + nameText);
}

Json InventoryReader::item(const void* stack, int index, Fields fields) const {
    const std::optional<std::string_view> text = itemId(stack);
    if (!text) return Json(cJSON_CreateNull(), cJSON_Delete);
    auto result = object();
    setString(result.get(), "id", std::string(*text));

    cJSON* restrictions = nullptr;
    if (fields == Fields::Restrictions) restrictions = result.get();
    const SlotMetadata data = metadata(stack, index, restrictions);
    cJSON_AddNumberToObject(result.get(), "aux", data.aux);
    cJSON_AddNumberToObject(result.get(), "count", data.count);
    cJSON_AddNumberToObject(result.get(), "numericId", data.numericId);
    if (data.network) cJSON_AddNumberToObject(result.get(), "networkId", data.networkId);
    if (fields != Fields::Snapshot) return result;
    const auto maximum = static_cast<int16_t>(reinterpret_cast<int32_t(*)(const void*)>(maximumDamage)(stack));
    const auto used = static_cast<int16_t>(reinterpret_cast<int32_t(*)(const void*)>(damage)(stack));
    if (maximum >= 0 && used >= 0 && used <= maximum) {
        cJSON_AddNumberToObject(result.get(), "damage", used);
        cJSON_AddNumberToObject(result.get(), "maxDamage", maximum);
    }
    return result;
}

void* InventoryReader::inventoryComponent(void* player) const {
    auto* component = reinterpret_cast<void*(*)(void*)>(inventory)(player);
    if (!component || field<uint8_t>(component, abi::InventoryRead_unavailableOffset))
        throw Error("inventory_unavailable", "玩家背包尚未就绪");
    auto* container = field<void*>(component, abi::InventoryRead_containerOffset);
    if (!container) throw Error("inventory_unavailable", "玩家背包容器尚未就绪");
    return component;
}

int32_t InventoryReader::selectedIndex(void* component) const {
    constexpr unsigned slotShift = 32;
    constexpr int32_t hotbarSize = 9;
    const uint64_t packed = reinterpret_cast<uint64_t(*)(void*)>(selected)(component);
    const int32_t index = static_cast<int32_t>(packed >> slotShift);
    if (index < 0 || index >= hotbarSize) throw Error("inventory_unavailable", "快捷栏尚未就绪");
    return index;
}

std::optional<atlas::HeldMap> InventoryReader::heldMap(void* player) const {
    constexpr std::string_view vanilla = "minecraft:";
    void* component = inventoryComponent(player);
    void* container = field<void*>(component, abi::InventoryRead_containerOffset);
    const int32_t index = selectedIndex(component);
    const void* stack = slot(container, index);
    const std::optional<std::string_view> name = itemId(stack);
    if (!name) return {};
    std::string_view type = *name;
    if (type.starts_with(vanilla)) type.remove_prefix(vanilla.size());
    if (type != "filled_map" && type != "locator_map" && type != "map") return {};
    const NativeTag root{field<const void*>(stack, abi::InventoryInspection_stackTag), tagTables};
    const std::optional<int64_t> id = root.member("map_uuid").integer();
    if (!id || *id == -1) return {};
    const SlotMetadata data = metadata(stack, index, nullptr);
    return atlas::HeldMap{*id, index, data.numericId, data.networkId};
}

Json InventoryReader::inspectHeldItem(void* player) const {
    void* component = inventoryComponent(player);
    void* container = field<void*>(component, abi::InventoryRead_containerOffset);
    const int32_t index = selectedIndex(component);
    const void* stack = slot(container, index);
    Json value = item(stack, index);
    if (!cJSON_IsNull(value.get())) {
        customName(value.get(), stack);
        enchantments(cJSON_AddObjectToObject(value.get(), "enchantments"), stack);
        glint(value.get(), stack);
        rarity(value.get(), stack);
    }
    Json result = object();
    cJSON_AddNumberToObject(result.get(), "selectedSlot", index);
    cJSON_AddItemToObject(result.get(), "item", value.release());
    return result;
}

Json InventoryReader::capture(void* player) const {
    void* component = inventoryComponent(player);
    void* container = field<void*>(component, abi::InventoryRead_containerOffset);
    const int32_t selectedSlot = selectedIndex(component);
    auto result = object();
    cJSON_AddNumberToObject(result.get(), "selectedSlot", selectedSlot);
    auto* items = cJSON_AddArrayToObject(result.get(), "items");
    for (int index = 0; index < 36; ++index) {
        auto value = item(slot(container, index), index);
        if (cJSON_IsNull(value.get())) continue;
        cJSON_AddNumberToObject(value.get(), "slot", index);
        cJSON_AddItemToArray(items, value.release());
    }
    auto worn = equipment(player, 3);
    for (const auto* key : {"armor", "offhand"}) {
        if (auto* value = cJSON_DetachItemFromObjectCaseSensitive(worn.get(), key))
            cJSON_AddItemToObject(result.get(), key, value);
    }
    return result;
}

Json InventoryReader::equipment(void* player, int group) const {
    auto result = object();
    const auto component = actorComponent(player, abi::InventoryRead_equipmentHash);
    if (component) {
        const auto* row = actorComponentData(*component, 16);
        auto* armor = field<void*>(row, 8);
        auto* hands = field<void*>(row, 0);
        if ((group & 1) && armor) {
            auto* entries = cJSON_AddArrayToObject(result.get(), "armor");
            for (int index = 0; index < 4; ++index) cJSON_AddItemToArray(entries, item(slot(armor, index), index).release());
        }
        if ((group & 2) && hands)
            cJSON_AddItemToObject(result.get(), "offhand", item(slot(hands, 1), 1).release());
    }
    if (!cJSON_GetArraySize(result.get())) setString(result.get(), "error", "equipment_unavailable");
    return result;
}

void InventoryReader::customName(cJSON* result, const void* stack) const {
    const NativeTag root{field<const void*>(stack, abi::InventoryInspection_stackTag), tagTables};
    const auto customName = root.member("display").member("Name").text();
    if (customName) setString(result, "customName", std::string(*customName));
    else cJSON_AddNullToObject(result, "customName");
}

void InventoryReader::enchantments(cJSON* result, const void* stack) const {
    const NativeTag root{field<const void*>(stack, abi::InventoryInspection_stackTag), tagTables};
    const auto present = reinterpret_cast<bool(*)(const void*)>(enchantmentPresence)(stack);
    cJSON_AddBoolToObject(result, "hasEnchantmentData", present);
    auto entries = Json(cJSON_CreateArray(), cJSON_Delete);
    std::array<int16_t, 3> levels{};
    uint64_t seen = 0;
    bool knownLevels = true;
    const auto list = root.member("ench");
    if (present && !list.is(9)) entries.reset();
    if (present && entries) {
        for (size_t index = 0; index < list.size(); ++index) {
            const auto row = list.element(index);
            const auto idTag = row.member("id"), levelTag = row.member("lvl");
            if (!idTag.is(2) || !levelTag.is(2)) { entries.reset(); break; }
            const auto id = field<int16_t>(idTag.value, abi::NativeTag_payload);
            const auto level = field<int16_t>(levelTag.value, abi::NativeTag_payload);
            auto* entry = cJSON_CreateObject();
            cJSON_AddNumberToObject(entry, "id", id);
            cJSON_AddNumberToObject(entry, "level", level);
            cJSON_AddItemToArray(entries.get(), entry);
            if (id < 0 || id > 41) { knownLevels = false; continue; }
            const uint64_t bit = uint64_t{1} << id;
            if (seen & bit) continue;
            seen |= bit;
            if (id == 15) levels[0] = level;
            if (id == 16) levels[1] = level;
            if (id == 18) levels[2] = level;
        }
    }
    if (entries && knownLevels) {
        auto* values = cJSON_AddObjectToObject(result, "levels");
        cJSON_AddNumberToObject(values, "efficiency", levels[0]);
        cJSON_AddNumberToObject(values, "silkTouch", levels[1]);
        cJSON_AddNumberToObject(values, "fortune", levels[2]);
    } else cJSON_AddNullToObject(result, "levels");
    if (entries) cJSON_AddItemToObject(result, "entries", entries.release());
    else cJSON_AddNullToObject(result, "entries");
}

std::optional<int32_t> InventoryReader::maximumUseTicks(const void* stack) const {
    const void* nativeItem = field<const void*>(field<const void*>(stack, 8), 0);
    const uintptr_t* table = field<const uintptr_t*>(nativeItem, 0);
    if (table[abi::Trajectory_maximumUseSlot] != useDuration) return std::nullopt;
    const int32_t ticks = reinterpret_cast<int32_t(*)(const void*, const void*)>(useDuration)(nativeItem, stack);
    constexpr int32_t maximumTicks = 72'000;
    if (ticks < 0 || ticks > maximumTicks) return std::nullopt;
    return ticks;
}

void InventoryReader::useProperties(cJSON* result, const void* stack) const {
    cJSON_AddNumberToObject(result, "animation", reinterpret_cast<uint8_t(*)(const void*)>(useAnimation)(stack));
    const std::optional<int32_t> ticks = maximumUseTicks(stack);
    if (ticks) cJSON_AddNumberToObject(result, "maxUseTicks", *ticks);
    else cJSON_AddNullToObject(result, "maxUseTicks");
}

void InventoryReader::glint(cJSON* result, const void* stack) const {
    const auto* nativeItem = field<const void*>(field<const void*>(stack, 8), 0);
    const auto* table = field<const uintptr_t*>(nativeItem, 0);
    const auto glint = table[abi::Item_hasGlintVirtualSlot];
    if (glint == itemGlint || glint == componentGlint)
        cJSON_AddBoolToObject(result, "hasGlint", reinterpret_cast<bool(*)(const void*)>(stackGlint)(stack));
    else cJSON_AddNullToObject(result, "hasGlint");
}

void InventoryReader::rarity(cJSON* result, const void* stack) const {
    const auto* nativeItem = field<const void*>(field<const void*>(stack, 8), 0);
    const auto* table = field<const uintptr_t*>(nativeItem, 0);
    if (table[abi::Item_baseRarityVirtualSlot] == baseRarity &&
        table[abi::Item_effectiveRarityVirtualSlot] == effectiveRarity) {
        const auto base = reinterpret_cast<int32_t(*)(const void*)>(baseRarity)(nativeItem);
        const auto effective = reinterpret_cast<int32_t(*)(const void*, const void*)>(effectiveRarity)(nativeItem, stack);
        if (base >= 0 && base <= 3 && effective >= 0 && effective <= 3) {
            constexpr int tints[]{0xffffff, 0xffff55, 0x55ffff, 0xff55ff};
            auto* rarity = cJSON_AddObjectToObject(result, "rarity");
            cJSON_AddNumberToObject(rarity, "base", base);
            cJSON_AddNumberToObject(rarity, "effective", effective);
            cJSON_AddNumberToObject(rarity, "tint", tints[effective]);
            return;
        }
    }
    cJSON_AddNullToObject(result, "rarity");
}

Json InventoryReader::inspectEquipment(void* player, int group, int index) const {
    const auto component = actorComponent(player, abi::InventoryRead_equipmentHash);
    auto result = object();
    const auto* row = component ? actorComponentData(*component, 16) : nullptr;
    auto* container = row ? field<void*>(row, group == 1 ? 8 : 0) : nullptr;
    if (!container) {
        setString(result.get(), "error", "equipment_inspection_unavailable");
        return result;
    }
    setString(result.get(), "region", group == 1 ? "armor" : "offhand");
    cJSON_AddNumberToObject(result.get(), "slot", index);
    const auto* stack = slot(container, index);
    auto value = item(stack, index);
    if (!cJSON_IsNull(value.get())) {
        customName(value.get(), stack);
        enchantments(cJSON_AddObjectToObject(value.get(), "enchantments"), stack);
        useProperties(cJSON_AddObjectToObject(value.get(), "useProperties"), stack);
        glint(value.get(), stack);
        rarity(value.get(), stack);
    }
    cJSON_AddItemToObject(result.get(), "item", value.release());
    return result;
}

Json InventoryReader::stackInfo(void* container, int firstIndex, int secondIndex) const {
    auto result = object();
    const void* first = nullptr;
    const void* second = nullptr;
    const auto append = [&](const char* key, int index) -> const void* {
        const auto* stack = slot(container, index);
        const Json value = item(stack, index, Fields::Summary);
        const bool occupied = !cJSON_IsNull(value.get());
        auto* row = cJSON_AddObjectToObject(result.get(), key);
        cJSON_AddNumberToObject(row, "slot", index);
        cJSON_AddBoolToObject(row, "occupied", occupied);
        cJSON_AddNumberToObject(row, "count", occupied ? cJSON_GetObjectItemCaseSensitive(value.get(), "count")->valueint : 0);
        if (!occupied) return nullptr;
        if (const auto* network = cJSON_GetObjectItemCaseSensitive(value.get(), "networkId"))
            cJSON_AddItemToObject(row, "networkId", cJSON_Duplicate(network, true));
        const auto maximum = reinterpret_cast<uint8_t(*)(const void*)>(stackLimit)(stack);
        if (!maximum) throw Error("stack_limit_unavailable", "物品堆叠上限不可用");
        cJSON_AddNumberToObject(row, "maxStackSize", maximum);
        return stack;
    };
    first = append("first", firstIndex);
    if (secondIndex >= 0) second = append("second", secondIndex);
    else cJSON_AddNullToObject(result.get(), "second");
    if (first && second)
        cJSON_AddBoolToObject(result.get(), "canStack", reinterpret_cast<bool(*)(const void*, const void*)>(canStack)(second, first));
    else cJSON_AddNullToObject(result.get(), "canStack");
    return result;
}

void InventoryReader::blockMapping(cJSON* result, const void* stack) const {
    const auto* block = field<const void*>(stack, abi::InventoryInspection_stackBlock);
    setString(result, "state", block ? "block" : "none");
    cJSON_AddNumberToObject(result, "blockRuntimeId", block ? field<int32_t>(block, abi::InventoryInspection_blockRuntimeId) : 0);
    if (!block) {
        cJSON_AddNullToObject(result, "block");
        return;
    }
    const auto* legacy = field<const void*>(block, abi::PlayerEnvironment_blockLegacy);
    auto* value = cJSON_AddObjectToObject(result, "block");
    setString(value, "id", blockIdentifier(legacy));
    cJSON_AddNumberToObject(value, "legacyId", blockLegacyId(legacy));
}

Json InventoryReader::previewError(const std::string& code) {
    return previewResult(code, "auto", -1, "", {}, {}, false);
}

Json InventoryReader::previewShulker(void* player, int clicked, const ShulkerIconCapture& captureIcons) const {
    void* component = inventoryComponent(player);
    void* container = field<void*>(component, abi::InventoryRead_containerOffset);
    const bool hasClick = clicked >= 0;
    int index = hasClick ? clicked : selectedIndex(component);
    const void* stack = slot(container, index);
    std::optional<std::string_view> id = itemId(stack);
    bool shulker = id && isShulker(*id);
    // A non-box click still describes the clicked item unless the hand contains a box.
    if (hasClick && !shulker) {
        const int hand = selectedIndex(component);
        const void* held = slot(container, hand);
        const std::optional<std::string_view> heldId = itemId(held);
        if (heldId && isShulker(*heldId)) {
            index = hand;
            stack = held;
            id = heldId;
            shulker = true;
        }
    }
    const bool selected = index == clicked;
    SlotMetadata data{};
    std::string_view identifier;
    if (id) {
        identifier = *id;
        data = metadata(stack, index, nullptr);
    }
    Json result = previewResult("", selected ? "selected_inventory" : "held", index,
        selected ? "native_slot_button_live" : "native_held", identifier, data, shulker);
    uint64_t nativeRevision = 0;
    if (shulker) {
        std::vector<std::pair<int, int>> listIndices;
        std::string fingerprint = std::to_string(index) + "|" + std::to_string(data.networkId) + "|";
        shulkerItems(*cJSON_GetObjectItemCaseSensitive(result.get(), "items"), stack, &listIndices, &fingerprint);
        if (captureIcons && !listIndices.empty())
            nativeRevision = captureIcons(stack, fingerprint, listIndices);
    }
    cJSON_AddNumberToObject(result.get(), "nativeIconRevision", static_cast<double>(nativeRevision));
    return result;
}

void InventoryReader::shulkerItems(cJSON& items, const void* stack,
    std::vector<std::pair<int, int>>* listIndices, std::string* fingerprint) const {
    const NativeTag root{field<const void*>(stack, abi::InventoryInspection_stackTag), tagTables};
    bool ambiguousItems;
    const NativeTag list = root.memberIgnoringCase("Items", &ambiguousItems);
    if (ambiguousItems) throw Error("ambiguous_native_items", "潜影盒包含多个 Items 标签");
    if (!list.value) return;
    if (!list.is(9)) invalidShulker();
    const size_t itemCount = list.size();
    if (itemCount > shulkerSlotCount) invalidShulker();
    std::vector<std::pair<int, Json>> rows;
    rows.reserve(itemCount);
    std::array<bool, shulkerSlotCount> seen{};
    for (size_t index = 0; index < itemCount; ++index) {
        const NativeTag entry = list.element(index);
        const int target = shulkerNumber(entry, {"Slot"}, 0, shulkerSlotCount - 1, -1);
        const int count = shulkerNumber(entry, {"Count"}, 1, UINT16_MAX, 0);
        const int aux = shulkerNumber(entry, {"Damage", "aux", "data"}, INT16_MIN, UINT16_MAX, 0);
        const std::string itemId = shulkerItemId(entry);
        if (target < 0 || count == 0 || seen[target] || itemId.empty() || itemId.size() > shulkerItemIdLimit ||
            !validItemText(itemId)) invalidShulker();
        seen[target] = true;
        if (listIndices) listIndices->emplace_back(target, static_cast<int>(index));
        if (fingerprint) {
            *fingerprint += std::to_string(target) + ":" + itemId + ":" + std::to_string(count) + ":" +
                std::to_string(aux) + ";";
        }
        Json row = object();
        cJSON_AddNumberToObject(row.get(), "slot", target);
        setString(row.get(), "id", itemId);
        cJSON_AddNumberToObject(row.get(), "count", count);
        cJSON_AddNumberToObject(row.get(), "aux", aux);
        rows.emplace_back(target, std::move(row));
    }
    std::sort(rows.begin(), rows.end(), [](const auto& left, const auto& right) { return left.first < right.first; });
    for (auto& [index, row] : rows) cJSON_AddItemToArray(&items, row.release());
}

Json InventoryReader::inspectInventory(void* player, std::string_view name, int index, int second) const {
    auto* component = inventoryComponent(player);
    auto* container = field<void*>(component, abi::InventoryRead_containerOffset);
    if (name == "requestInventoryStackInfo") return stackInfo(container, index, second);
    const auto* stack = slot(container, index);
    const Fields fields = name == "requestInventoryBlockRestrictions" ? Fields::Restrictions : Fields::Summary;
    Json value = item(stack, index, fields);
    const bool occupied = !cJSON_IsNull(value.get());
    auto result = object();
    cJSON_AddNumberToObject(result.get(), "slot", index);
    if (name == "requestInventoryShulkerContents") {
        const bool shulker = occupied && isShulker(stringField(value.get(), "id"));
        cJSON_AddBoolToObject(result.get(), "isShulkerBox", shulker);
        if (occupied) {
            cJSON_DeleteItemFromObjectCaseSensitive(value.get(), "numericId");
            cJSON_DeleteItemFromObjectCaseSensitive(value.get(), "networkId");
        }
        cJSON_AddItemToObject(result.get(), "outer", value.release());
        if (shulker) shulkerItems(*cJSON_AddArrayToObject(result.get(), "items"), stack);
        else cJSON_AddNullToObject(result.get(), "items");
        return result;
    }
    if (name == "requestInventoryBlockMapping" || name == "requestInventoryCrossbowCharge") {
        cJSON_AddItemToObject(result.get(), "itemId", occupied ?
            cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(value.get(), "id"), true) : cJSON_CreateNull());
        if (name == "requestInventoryBlockMapping") {
            if (occupied) blockMapping(result.get(), stack);
            else {
                setString(result.get(), "state", "empty");
                cJSON_AddNullToObject(result.get(), "blockRuntimeId");
                cJSON_AddNullToObject(result.get(), "block");
            }
        } else {
            const bool crossbow = occupied && stringField(value.get(), "id") == "minecraft:crossbow";
            setString(result.get(), "state", crossbow ? "crossbow" : occupied ? "other_item" : "empty");
            if (crossbow) cJSON_AddBoolToObject(result.get(), "charged", reinterpret_cast<bool(*)(const void*)>(isCharged)(stack));
            else cJSON_AddNullToObject(result.get(), "charged");
        }
        return result;
    }
    cJSON_AddBoolToObject(result.get(), "occupied", occupied);
    if (name == "requestInventoryCustomName" || name == "requestInventoryBlockRestrictions") {
        cJSON_AddItemToObject(result.get(), "id", occupied ?
            cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(value.get(), "id"), true) : cJSON_CreateNull());
        if (name == "requestInventoryCustomName") {
            if (occupied) customName(result.get(), stack);
            else cJSON_AddNullToObject(result.get(), "customName");
        } else {
            for (const char* key : {"canPlaceOn", "canDestroy"}) {
                if (occupied) cJSON_AddItemToObject(result.get(), key, cJSON_DetachItemFromObjectCaseSensitive(value.get(), key));
                else cJSON_AddNullToObject(result.get(), key);
            }
        }
    } else if (name == "requestInventoryUseProperties") {
        if (occupied) useProperties(result.get(), stack);
        else {
            cJSON_AddNullToObject(result.get(), "animation");
            cJSON_AddNullToObject(result.get(), "maxUseTicks");
        }
    } else {
        cJSON_AddNumberToObject(result.get(), "count", occupied ? cJSON_GetObjectItemCaseSensitive(value.get(), "count")->valueint : 0);
        if (const auto* network = cJSON_GetObjectItemCaseSensitive(value.get(), "networkId"))
            cJSON_AddItemToObject(result.get(), "networkId", cJSON_Duplicate(network, true));
        if (name == "requestInventoryRarity") {
            if (occupied) rarity(result.get(), stack);
            else cJSON_AddNullToObject(result.get(), "rarity");
        } else if (occupied) {
            enchantments(result.get(), stack);
            glint(result.get(), stack);
        } else {
            for (const auto* key : {"hasEnchantmentData", "levels", "entries", "hasGlint"})
                cJSON_AddNullToObject(result.get(), key);
        }
    }
    return result;
}

}
