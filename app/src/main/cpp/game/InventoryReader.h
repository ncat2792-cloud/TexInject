#pragma once

#include "Signatures.h"
#include "core/Json.h"
#include "services/AtlasClues.h"
#include "services/InventoryTransactions.h"
#include "services/HotbarRefill.h"
#include "services/ToolSelection.h"
#include "services/Farming.h"
#include "services/ChestPlan.h"
#include <array>
#include <atomic>

namespace infinite::net { struct SlotMetadata; }

namespace infinite::game {

class InventoryReader {
public:
    void install(Signatures& signatures);
    void installInspection(Signatures& signatures);
    void installMining(Signatures& signatures);
    bool ready() const { return installed.load(std::memory_order_acquire); }
    bool inspectionReady() const { return inspectionInstalled.load(std::memory_order_acquire); }
    bool miningReady() const { return miningInstalled.load(std::memory_order_acquire); }
    // The caller borrows the player exclusively during a game update.
    bool selectedItemIs(void* player, std::string_view identifier) const;
    bool selectedItemMatches(void* player, bool (*matches)(std::string_view)) const;
    void forEachLightSlot(void* player, const std::function<void(std::string_view, bool armor)>& visit) const;
    struct SelectedStack {
        std::string identifier;
        int slot;
        int32_t stackId;
        std::optional<int32_t> maximumUseTicks;
    };
    std::optional<SelectedStack> selectedStack(void* player, bool (*supports)(std::string_view)) const;
    std::optional<atlas::HeldMap> heldMap(void* player) const;
    struct MapStackInfo {
        int64_t mapUuid = -1;
        std::string displayName;
    };
    std::optional<MapStackInfo> stackMapInfo(const void* stack) const;
    std::optional<int> findRenamedMapSlot(void* player, int64_t expectedMapUuid, std::string_view expectedName) const;
    using ShulkerIconCapture = std::function<uint64_t(const void*, const std::string&,
        const std::vector<std::pair<int, int>>&)>;
    Json inspectHeldItem(void* player) const;
    Json previewShulker(void* player, int clicked, const ShulkerIconCapture& captureIcons = {}) const;
    static Json previewError(const std::string& code);
    Json capture(void* player) const;
    std::optional<InventoryTransactions::Slot> transactionSlot(void* player, InventoryTransactions::Position position) const;
    std::string_view transferError(void* player, const InventoryTransactions::Transfer& transfer) const;
    HotbarRefill::Snapshot refillSnapshot(void* player,
        std::optional<std::string_view> watchedItemId = std::nullopt) const;
    uint8_t selectedHotbar(void* player) const;
    ToolInventory tools(void* player, const void* block, bool backpack) const;
    enum class AutomationFields { Identity, Farming };
    farming::Inventory automationInventory(void* player, AutomationFields fields) const;
    Json equipment(void* player, int group) const;
    Json inspectEquipment(void* player, int group, int index) const;
    Json inspectInventory(void* player, std::string_view name, int index, int second = -1) const;

private:
    friend class InventoryTransactionPort;
    friend class ContainerScenes;
    friend class ChestPagerFeature;
    friend class BuildingMapMaker;
    chest::Stock chestStock(const void* stack, uint16_t index) const;
    std::string_view transferError(const void* source, const void* destination,
        const InventoryTransactions::Transfer& transfer) const;
    bool serializePlayerSlot(void* player, uint16_t index, std::string& slotContext, std::string& itemBytes) const;
    void* inventoryComponent(void* player) const;
    int32_t selectedIndex(void* component) const;
    const void* slot(void* container, int index) const;
    std::optional<std::string_view> itemId(const void* stack) const;
    std::optional<InventoryTransactions::Slot> transactionStack(const void* stack, InventoryTransactions::Position position) const;
    net::SlotMetadata metadata(const void* stack, int index, cJSON* restrictions, std::string* identity = nullptr) const;
    enum class Fields { Snapshot, Summary, Restrictions };
    Json item(const void* stack, int index, Fields fields = Fields::Snapshot) const;
    Json stackInfo(void* container, int first, int second) const;
    void blockMapping(cJSON* result, const void* stack) const;
    void shulkerItems(cJSON& items, const void* stack, std::vector<std::pair<int, int>>* listIndices = nullptr,
        std::string* fingerprint = nullptr) const;
    void customName(cJSON* result, const void* stack) const;
    void enchantments(cJSON* result, const void* stack) const;
    std::optional<int32_t> maximumUseTicks(const void* stack) const;
    void useProperties(cJSON* result, const void* stack) const;
    void glint(cJSON* result, const void* stack) const;
    void rarity(cJSON* result, const void* stack) const;
    std::atomic<bool> installed{false};
    std::atomic<bool> inspectionInstalled{false};
    std::atomic<bool> miningInstalled{false};
    uintptr_t inventory = 0, selected = 0, identifier = 0;
    uintptr_t maximumDamage = 0, damage = 0;
    uintptr_t slotConstructor = 0, slotWrite = 0, slotDestructor = 0;
    uintptr_t streamConstructor = 0, streamDestructor = 0;
    uintptr_t enchantmentPresence = 0, useAnimation = 0, useDuration = 0;
    uintptr_t stackGlint = 0, itemGlint = 0, componentGlint = 0, baseRarity = 0, effectiveRarity = 0;
    uintptr_t stackLimit = 0, canStack = 0, isCharged = 0;
    uintptr_t destroyProgress = 0, enchantmentLevel = 0;
    std::array<uintptr_t, 12> tagTables{};
};

}
