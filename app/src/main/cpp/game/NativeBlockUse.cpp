#include "NativeBlockUse.h"
#include "InventoryReader.h"
#include "NativeInventoryRequest.h"
#include "PlayerEnvironment.h"
#include "generated/Layout.h"
#include <cassert>
#include <cmath>

namespace infinite::game {
namespace {
using State = PlayerActions::State;
using NativeCall = void(*)(void*);

template<class T>
void write(void* object, size_t offset, const T& value) {
    std::memcpy(static_cast<unsigned char*>(object) + offset, &value, sizeof(value));
}

struct Transaction {
    EngineSelection owned;
    NativeCall destroy;
    explicit Transaction(const NativeBlockUse::Targets& targets)
        : owned(reinterpret_cast<EngineSelection(*)(int32_t)>(targets.factory)(abi::NativeItemUse_factoryKind)),
          destroy(reinterpret_cast<NativeCall>(targets.transactionDestructor)) {
        if (!owned.value) throw Error("inventory_allocation", "原生 ItemUse 分配失败");
    }
    ~Transaction() { if (owned.value) destroy(owned.value); }
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
};

struct Packet {
    alignas(8) std::array<unsigned char, abi::NativeItemUse_packetBytes> bytes{};
    NativeCall destroy;
    Packet(const NativeBlockUse::Targets& targets, Transaction& transaction)
        : destroy(reinterpret_cast<NativeCall>(targets.packetDestructor)) {
        reinterpret_cast<void(*)(void*, void**, bool)>(targets.packetConstructor)(
            bytes.data(), &transaction.owned.value, true);
        assert(transaction.owned.value == nullptr);
    }
    ~Packet() { destroy(bytes.data()); }
    Packet(const Packet&) = delete;
    Packet& operator=(const Packet&) = delete;
};
}

NativeBlockUse::Targets NativeBlockUse::resolve(Signatures& signatures) {
    const Targets result{
        .factory = signatures.resolve("InventoryTransaction_factory"),
        .packetConstructor = signatures.resolve("InventoryTransactionPacket_constructor"),
        .packetDestructor = signatures.resolve("InventoryTransactionPacket_completeDestructor"),
        .transactionDestructor = signatures.resolve("NativeItemUse_deletingDestructor"),
        .setItem = signatures.resolve("NativeItemUse_setItem"),
        .setBlock = signatures.resolve("NativeItemUse_setBlock"),
        .selectedItem = signatures.resolve("LocalPlayer_getSelectedItem"),
        .position = signatures.resolve("Actor_getPositionRef"),
    };
    const Image& image = signatures.image();
    const uintptr_t table = signatures.resolve("NativeItemUse_table");
    const uintptr_t packet = signatures.resolve("InventoryTransactionPacket_vtableAddressPoint");
    const std::array<std::pair<size_t, const char*>, 4> useSlots{{
        {0, "NativeItemUse_destructor"}, {1, "NativeItemUse_deletingDestructor"},
        {3, "NativeItemUse_writer"}, {4, "NativeItemUse_type"}}};
    for (const std::pair<size_t, const char*>& slot : useSlots)
        if (image.pointer(table + slot.first * sizeof(uintptr_t)) != signatures.resolve(slot.second))
            throw Error("game_signature", "ItemUse 虚表槽不匹配");
    const std::array<std::pair<size_t, const char*>, 5> packetSlots{{
        {0, "InventoryTransactionPacket_completeDestructor"}, {1, "InventoryTransactionPacket_deletingDestructor"},
        {2, "NativeItemUse_packetId"}, {8, "NativeItemUse_packetWriter"}, {13, "NativeItemUse_packetMode"}}};
    for (const std::pair<size_t, const char*>& slot : packetSlots)
        if (image.pointer(packet + slot.first * sizeof(uintptr_t)) != signatures.resolve(slot.second))
            throw Error("game_signature", "ItemUse 包虚表槽不匹配");
    if (image.pageAddress(result.factory + abi::NativeItemUse_factoryTablePageOffset,
            result.factory + abi::NativeItemUse_factoryTableLoadOffset) != table ||
        image.pageAddress(result.packetConstructor + abi::NativeItemUse_packetTablePageOffset,
            result.packetConstructor + abi::NativeItemUse_packetTableLoadOffset) != packet ||
        image.branch(result.factory + abi::NativeItemUse_factoryAllocateOffset) != signatures.resolve("InventoryRequest_allocate"))
        throw Error("game_signature", "ItemUse 工厂或包构造关系已变化");
    if (image.branch(result.setItem + abi::NativeItemUse_stackDescriptorCallOffset) != signatures.resolve("NativeItemUse_stackDescriptor") ||
        image.branch(result.setItem + abi::NativeItemUse_descriptorAssignCallOffset) != signatures.resolve("NativeItemUse_descriptorAssign") ||
        image.branch(result.setBlock + abi::NativeItemUse_blockRuntimeCallOffset) != signatures.resolve("NativeItemUse_blockRuntime") ||
        image.branch(signatures.resolve("NativeItemUse_writer") + abi::NativeItemUse_descriptorWriterCallOffset) !=
            signatures.resolve("NativeItemUse_descriptorWriter"))
        throw Error("game_signature", "ItemUse 物品和方块描述符关系已变化");
    return result;
}

void NativeBlockUse::install(Signatures& signatures) {
    if (ready()) return;
    targets = resolve(signatures);
    installed.store(true, std::memory_order_release);
}

PlayerActions::Result NativeBlockUse::place(void* player, void* client, const PlayerActions::Request& request,
    const std::function<bool()>& current) const {
    assert(ready() && request.block && request.held);
    if (!sender.hasSender()) return {State::Rejected, "player_action_sender_unavailable"};
    const PlayerActions::Request::HeldStack& expected = *request.held;
    if (inventory.selectedHotbar(player) != expected.slot) return {State::Rejected, "selection_changed"};
    const std::optional<InventoryTransactions::Slot> selected = inventory.transactionSlot(player,
        {InventoryTransactions::Position::playerInventory, expected.slot});
    if (!selected || selected->stackId != expected.networkId) return {State::Rejected, "source_changed"};
    void* dimension = reinterpret_cast<void*(*)(void*)>(environment.dimension)(player);
    const PlayerEnvironment::BlockSource source = environment.openBlocks(client, dimension);
    if (source.error) return {State::Rejected, source.error};
    const PlayerActions::Block& block = *request.block;
    const PlayerEnvironment::BlockPos position{block.x, block.y, block.z};
    const PlayerEnvironment::BlockView support = environment.readBlock(source, position);
    if (support.error) return {State::Rejected, support.error};
    const std::array<float, 3> origin = *reinterpret_cast<const std::array<float, 3>*(*)(const void*)>(targets.position)(player);
    Transaction transaction(targets);
    void* value = transaction.owned.value;
    reinterpret_cast<void*(*)(void*, const void*)>(targets.setItem)(value,
        reinterpret_cast<const void*(*)(const void*)>(targets.selectedItem)(player));
    constexpr int32_t useOnBlock = 0;
    constexpr uint8_t playerTrigger = 0, hasBlock = 1;
    write(value, abi::NativeItemUse_actionOffset, useOnBlock);
    write(value, abi::NativeItemUse_triggerOffset, playerTrigger);
    write(value, abi::NativeItemUse_blockOffset, position);
    write(value, abi::NativeItemUse_faceOffset, block.face);
    write(value, abi::NativeItemUse_slotOffset, static_cast<int32_t>(expected.slot));
    write(value, abi::NativeItemUse_positionOffset, origin);
    write(value, abi::NativeItemUse_clickOffset, request.click);
    write(value, abi::NativeItemUse_hasBlockOffset, hasBlock);
    reinterpret_cast<void*(*)(void*, const void*)>(targets.setBlock)(value, support.block);
    const Packet packet(targets, transaction);
    if (!current()) return {State::Rejected, "player_action_admission_changed"};
    sender.sendPacket(packet.bytes.data());
    return {State::Submitted};
}

bool NativeBlockUse::useAir(void* player, uint8_t slot, int32_t networkId) const {
    assert(ready() && player);
    if (!sender.hasSender() || inventory.selectedHotbar(player) != slot) return false;
    const std::optional<InventoryTransactions::Slot> selected = inventory.transactionSlot(player,
        {InventoryTransactions::Position::playerInventory, slot});
    if (!selected || selected->stackId != networkId) return false;
    const std::array<float, 3> origin = *reinterpret_cast<const std::array<float, 3>*(*)(const void*)>(targets.position)(player);
    Transaction transaction(targets);
    void* value = transaction.owned.value;
    reinterpret_cast<void*(*)(void*, const void*)>(targets.setItem)(value,
        reinterpret_cast<const void*(*)(const void*)>(targets.selectedItem)(player));
    constexpr int32_t clickAir = 1;
    constexpr uint8_t playerTrigger = 0, noBlockFace = 255, noBlock = 0;
    constexpr PlayerEnvironment::BlockPos zeroBlock{0, 0, 0};
    constexpr std::array<float, 3> zeroClick{0.0f, 0.0f, 0.0f};
    write(value, abi::NativeItemUse_actionOffset, clickAir);
    write(value, abi::NativeItemUse_triggerOffset, playerTrigger);
    write(value, abi::NativeItemUse_blockOffset, zeroBlock);
    write(value, abi::NativeItemUse_faceOffset, noBlockFace);
    write(value, abi::NativeItemUse_slotOffset, static_cast<int32_t>(slot));
    write(value, abi::NativeItemUse_positionOffset, origin);
    write(value, abi::NativeItemUse_clickOffset, zeroClick);
    write(value, abi::NativeItemUse_hasBlockOffset, noBlock);
    const Packet packet(targets, transaction);
    sender.sendPacket(packet.bytes.data());
    return true;
}

}
