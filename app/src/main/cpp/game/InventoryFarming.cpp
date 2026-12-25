#include "InventoryReader.h"
#include "EngineTypes.h"
#include "platform/net/InventoryWire.h"
#include "generated/Layout.h"
#include <cassert>

namespace infinite::game {

farming::Inventory InventoryReader::automationInventory(void* player, AutomationFields fields) const {
    assert(ready() && (fields != AutomationFields::Farming || miningReady()));
    void* component = inventoryComponent(player);
    void* container = field<void*>(component, abi::InventoryRead_containerOffset);
    farming::Inventory result{static_cast<uint8_t>(selectedIndex(component))};
    constexpr int32_t fortuneId = 18, silkTouchId = 16;
    for (uint16_t index = 0; index < result.slots.size(); ++index) {
        const void* stack = slot(container, index);
        const std::optional<std::string_view> identifier = itemId(stack);
        if (!identifier) continue;
        const net::SlotMetadata data = metadata(stack, index, nullptr);
        farming::Item& item = result.slots[index];
        item.identifier = *identifier;
        item.networkId = data.networkId;
        item.count = static_cast<uint16_t>(data.count);
        if (fields == AutomationFields::Identity) continue;
        const int16_t maximum = static_cast<int16_t>(reinterpret_cast<int32_t(*)(const void*)>(maximumDamage)(stack));
        const int16_t used = static_cast<int16_t>(reinterpret_cast<int32_t(*)(const void*)>(damage)(stack));
        const int32_t fortune = reinterpret_cast<int32_t(*)(int32_t, const void*)>(enchantmentLevel)(fortuneId, stack);
        const int32_t silk = reinterpret_cast<int32_t(*)(int32_t, const void*)>(enchantmentLevel)(silkTouchId, stack);
        if (maximum < 0 || used < 0 || fortune < 0 || fortune > INT16_MAX || silk < 0 || silk > INT16_MAX)
            throw Error("inventory_unavailable", "原生种植物品数据无效");
        item.fortune = fortune;
        item.silkTouch = silk;
        item.remaining = maximum - used;
    }
    return result;
}

}
