#include "InventoryReader.h"
#include "platform/net/InventoryWire.h"
#include <cassert>

namespace infinite::game {

chest::Stock InventoryReader::chestStock(const void* stack, uint16_t index) const {
    assert(inspectionReady());
    chest::Stock result;
    const std::optional<std::string_view> id = itemId(stack);
    if (!id) return result;
    const net::SlotMetadata data = metadata(stack, index, nullptr, &result.identity);
    const uint8_t limit = reinterpret_cast<uint8_t(*)(const void*)>(stackLimit)(stack);
    if (!data.network || data.networkId <= 0 || limit == 0 || data.count > limit)
        throw Error("container_stack_unavailable", "容器物品缺少服务器栈标识或堆叠容量");
    result.id = *id;
    result.numericId = data.numericId;
    result.networkId = data.networkId;
    result.aux = static_cast<uint16_t>(data.aux);
    result.count = static_cast<uint16_t>(data.count);
    result.limit = limit;
    result.stackable = reinterpret_cast<bool(*)(const void*, const void*)>(canStack)(stack, stack);
    return result;
}

}
