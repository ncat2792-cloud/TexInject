#include "InventoryReader.h"
#include "EngineTypes.h"
#include "platform/net/InventoryWire.h"
#include "generated/Layout.h"
#include <cassert>
#include <cmath>

namespace infinite::game {

void InventoryReader::installMining(Signatures& signatures) {
    if (miningReady()) return;
    install(signatures);
    const uintptr_t progress = signatures.resolve("AutoTool_destroyProgressForStack");
    const uintptr_t blockSpeed = signatures.resolve("Block_getDestroySpeed");
    const uintptr_t harvest = signatures.resolve("ItemStack_CanHarvestForMining");
    const uintptr_t stackSpeed = signatures.resolve("ItemStack_GetDestroySpeedForBlock");
    const uintptr_t enchantment = signatures.resolve("ItemStack_getEnchantmentLevel");
    const Image& image = signatures.image();
    if (image.branch(progress + abi::AutoTool_firstBlockSpeedCallOffset) != blockSpeed ||
        image.branch(progress + abi::AutoTool_secondBlockSpeedCallOffset) != blockSpeed ||
        image.branch(progress + abi::AutoTool_harvestCallOffset) != harvest ||
        image.branch(progress + abi::AutoTool_stackSpeedCallOffset) != stackSpeed)
        throw Error("game_signature", "自动工具的原生挖掘进度公式已变化");
    destroyProgress = progress;
    enchantmentLevel = enchantment;
    miningInstalled.store(true, std::memory_order_release);
}

ToolInventory InventoryReader::tools(void* player, const void* block, bool backpack) const {
    assert(miningReady() && block != nullptr);
    void* component = inventoryComponent(player);
    void* container = field<void*>(component, abi::InventoryRead_containerOffset);
    ToolInventory result{static_cast<uint8_t>(selectedIndex(component))};
    uint16_t limit = InventoryTransactions::Position::hotbarSlots;
    if (backpack) limit = InventoryTransactions::Position::playerSlots;
    constexpr int32_t efficiencyId = 15;
    for (uint16_t index = 0; index < limit; ++index) {
        const void* stack = slot(container, index);
        const std::optional<std::string_view> identifier = itemId(stack);
        if (!identifier) continue;
        ToolCandidate& item = result.slots[index];
        item.identifier = *identifier;
        const int16_t maximum = static_cast<int16_t>(reinterpret_cast<int32_t(*)(const void*)>(maximumDamage)(stack));
        const int16_t used = static_cast<int16_t>(reinterpret_cast<int32_t(*)(const void*)>(damage)(stack));
        const int32_t efficiency = reinterpret_cast<int32_t(*)(int32_t, const void*)>(enchantmentLevel)(efficiencyId, stack);
        const net::SlotMetadata data = metadata(stack, index, nullptr);
        item.stackId = data.networkId;
        item.count = static_cast<uint16_t>(data.count);
        if (maximum < 0 || used < 0 || efficiency < 0 || efficiency > INT16_MAX) continue;
        const std::array<int32_t, 4> modifiers{0, 0, 0, efficiency};
        const float progress = reinterpret_cast<float(*)(const void*, const void*, const int32_t*)>(destroyProgress)(
            block, stack, modifiers.data());
        if (!std::isfinite(progress) || progress <= 0) continue;
        item.progress = progress;
        item.remainingDurability = maximum - used;
    }
    return result;
}

}
