#include "NativeInventoryRequest.h"

#include "EngineTypes.h"
#include "ActorComponents.h"
#include "HookManager.h"
#include "Signatures.h"
#include "generated/Layout.h"
#include "platform/net/ItemStackResponse.h"
#include "platform/net/InventoryWindowMessages.h"
#include "core/Json.h"
#include <algorithm>
#include <cassert>
#include <limits>
#include <elf.h>
#include <dobby.h>

namespace infinite::game {
namespace {

using Transactions = InventoryTransactions;
using NativeCall = void(*)(void*);
using NativeSend = void(*)(void*, const void*);

NativeInventoryRequest* inventoryHook = nullptr;
struct SenderObservation {
    bool observing = false;
    bool multiple = false;
    void* sender = nullptr;
};
thread_local SenderObservation frame;

void captureSender(void* sender, const void* packet) { inventoryHook->capture(sender, packet); }
bool acceptedInventoryPresentation(const void*) { return true; }
void inventoryPresentation(void*, DobbyRegisterContext* context) { inventoryHook->present(*context); }

void require(bool condition, const char* relationship) {
    if (!condition) throw Error("game_signature", relationship);
}

void requireTable(const Image& image, uintptr_t table, std::initializer_list<uintptr_t> slots) {
    for (uintptr_t expected : slots) {
        require(image.pointer(table) == expected, "物品请求虚表槽不匹配");
        table += sizeof(uintptr_t);
    }
}

struct RequestId {
    uintptr_t table;
    int32_t value;
};

struct PointerVector {
    void** begin;
    void** end;
    void** capacity;
};
static_assert(sizeof(PointerVector) == 24);

class EngineAllocation {
public:
    EngineAllocation(const NativeInventoryRequest::Targets& targets, size_t bytes)
        : destroyStorage(reinterpret_cast<NativeCall>(targets.deallocate)),
          address(reinterpret_cast<void*(*)(size_t)>(targets.allocate)(bytes)) {
        if (!address) throw Error("inventory_allocation", "原生物品请求分配失败");
    }

    EngineAllocation(const EngineAllocation&) = delete;
    EngineAllocation& operator=(const EngineAllocation&) = delete;
    ~EngineAllocation() {
        if (!address) return;
        if (destroyObject) destroyObject(address);
        destroyStorage(address);
    }

    void constructed(uintptr_t method) { destroyObject = reinterpret_cast<NativeCall>(method); }
    void* get() const { return address; }
    void** ownership() { return &address; }

private:
    NativeCall destroyStorage, destroyObject = nullptr;
    void* address;
};

void attach(const NativeInventoryRequest::Targets& targets, void* parent, size_t offset, EngineAllocation& child) {
    EngineAllocation storage(targets, sizeof(void*));
    void** first = static_cast<void**>(storage.get());
    *first = child.get();
    const PointerVector entry{first, first + 1, first + 1};
    std::memcpy(static_cast<unsigned char*>(parent) + offset, &entry, sizeof(entry));
    *child.ownership() = nullptr;
    *storage.ownership() = nullptr;
}

struct RequestPacket {
    const NativeCall destroy;
    alignas(8) std::array<unsigned char, abi::InventoryRequest_packetBytes> bytes{};

    RequestPacket(const NativeInventoryRequest::Targets& targets, EngineAllocation& batch)
        : destroy(reinterpret_cast<NativeCall>(targets.destroyPacket)) {
        reinterpret_cast<void(*)(void*, void**)>(targets.makePacket)(bytes.data(), batch.ownership());
        assert(!batch.get());
    }
    RequestPacket(const RequestPacket&) = delete;
    RequestPacket& operator=(const RequestPacket&) = delete;
    ~RequestPacket() { destroy(bytes.data()); }
};

struct alignas(8) RequestSlot {
    std::array<unsigned char, abi::InventoryRequest_containerBytes> bytes{};
    RequestSlot(net::StackContainer group, uint8_t slotIndex, int32_t stackId) {
        bytes.front() = static_cast<uint8_t>(group);
        bytes[abi::InventoryRequest_containerSlotOffset] = slotIndex;
        std::memcpy(bytes.data() + abi::InventoryRequest_containerStackIdOffset, &stackId, sizeof(stackId));
    }
    explicit RequestSlot(const Transactions::Slot& slot) {
        net::StackContainer group = net::StackContainer::Chest;
        if (slot.position.container == Transactions::Position::playerInventory) {
            group = net::StackContainer::Inventory;
            if (slot.position.slot < Transactions::Position::hotbarSlots) group = net::StackContainer::Hotbar;
        }
        bytes.front() = static_cast<uint8_t>(group);
        bytes[abi::InventoryRequest_containerSlotOffset] = static_cast<uint8_t>(slot.position.slot);
        std::memcpy(bytes.data() + abi::InventoryRequest_containerStackIdOffset, &slot.stackId, sizeof(slot.stackId));
    }
};

void constructAction(const NativeInventoryRequest::Targets& targets, EngineAllocation& action,
    const Transactions::Transfer& transfer) {
    const RequestSlot source(transfer.source);
    const RequestSlot destination(transfer.destination);
    if (transfer.kind == Transactions::Transfer::Kind::Swap) {
        reinterpret_cast<void(*)(void*, const void*, const void*)>(targets.swap)(action.get(),
            source.bytes.data(), destination.bytes.data());
    } else {
        assert(transfer.quantity > 0 && transfer.quantity <= UINT8_MAX);
        reinterpret_cast<void(*)(void*, uint8_t, const void*, const void*)>(targets.place)(action.get(),
            static_cast<uint8_t>(transfer.quantity), source.bytes.data(), destination.bytes.data());
    }
    action.constructed(targets.destroyAction);
}

}

NativeInventoryRequest::Targets NativeInventoryRequest::resolve(Signatures& signatures) {
    const Targets target{
        .send = signatures.resolve("InventoryRequest_send"),
        .allocate = signatures.resolve("InventoryRequest_allocate"),
        .deallocate = signatures.resolve("InventoryRequest_deallocate"),
        .place = signatures.resolve("InventoryRequest_placeCtor"),
        .swap = signatures.resolve("InventoryRequest_swapCtor"),
        .destroyAction = signatures.resolve("InventoryRequest_actionDtor"),
        .makeData = signatures.resolve("InventoryRequest_dataCtor"),
        .destroyData = signatures.resolve("InventoryRequest_dataDtor"),
        .destroyBatch = signatures.resolve("InventoryRequest_batchDtor"),
        .makePacket = signatures.resolve("InventoryRequest_packetCtor"),
        .destroyPacket = signatures.resolve("InventoryRequest_packetDtor"),
        .advanceId = signatures.resolve("InventoryRequest_idAdvance"),
        .assignId = signatures.resolve("InventoryRequest_idAssign"),
        .idTable = signatures.resolve("InventoryRequest_idAddressPoint"),
        .counter = signatures.resolve("InventoryRequest_counter"),
        .open = signatures.resolve("InventoryInteract_defaultCtor"),
        .close = signatures.resolve("InventoryClose_defaultCtor"),
        .runtimeId = signatures.resolve("InventoryInteract_runtimeId"),
        .uiCall = signatures.resolve("InventoryPresentation_openCall"),
        .uiMethod = signatures.resolve("InventoryPresentation_openInventory"),
    };
    const Image& image = signatures.image();
    const uintptr_t placeTable = signatures.resolve("InventoryRequest_placeAddressPoint");
    const uintptr_t placeDelete = signatures.resolve("InventoryRequest_placeDelete");
    const uintptr_t swapTable = signatures.resolve("InventoryRequest_swapAddressPoint");
    const uintptr_t swapDelete = signatures.resolve("InventoryRequest_swapDelete");
    const uintptr_t packetTable = signatures.resolve("InventoryRequest_packetAddressPoint");
    const uintptr_t dataDelete = signatures.resolve("InventoryRequest_ownedDataDeleteWitness");
    const uintptr_t packetBase = signatures.resolve("InventoryRequest_packetBaseWitness");
    requireTable(image, target.idTable + 2 * sizeof(uintptr_t), {target.advanceId, target.assignId});
    requireTable(image, placeTable, {target.destroyAction, placeDelete});
    requireTable(image, swapTable, {target.destroyAction, swapDelete});
    requireTable(image, packetTable, {target.destroyPacket, signatures.resolve("InventoryRequest_packetDelete"),
        signatures.resolve("InventoryRequest_packetId")});

    require(image.branch(target.destroyPacket + abi::InventoryRequest_packetBatchDestroyOffset) == target.destroyBatch &&
        image.branch(target.destroyBatch + abi::InventoryRequest_batchDataDeleteOffset) == dataDelete &&
        image.branch(dataDelete + abi::InventoryRequest_ownedDataFreeOffset) == target.deallocate &&
        image.branch(target.destroyData + abi::InventoryRequest_dataFreeOffset) == target.deallocate &&
        image.branch(placeDelete + abi::InventoryRequest_actionFreeOffset) == target.deallocate &&
        image.branch(swapDelete + abi::InventoryRequest_actionFreeOffset) == target.deallocate &&
        image.branch(signatures.resolve("InventoryRequest_managerWitness") + abi::InventoryRequest_managerAllocateOffset) == target.allocate,
        "物品请求分配和析构关系已变化");
    require(image.branch(target.makePacket + abi::InventoryRequest_packetBaseOffset) == packetBase &&
        image.pageAddress(target.makePacket + abi::InventoryRequest_packetTablePageOffset, target.makePacket + abi::InventoryRequest_packetTableLoadOffset) == packetTable &&
        image.pageAddress(target.makeData, target.makeData + 4) == target.idTable &&
        image.pageAddress(target.place + abi::InventoryRequest_placeTablePageOffset, target.place + abi::InventoryRequest_placeTableLoadOffset) == placeTable &&
        image.pageAddress(target.swap + abi::InventoryRequest_swapTablePageOffset, target.swap + abi::InventoryRequest_swapTableLoadOffset) == swapTable,
        "物品请求构造路径已变化");
    const uintptr_t copy = signatures.resolve("InventoryNetVariant_copyTable");
    const uintptr_t destroy = signatures.resolve("InventoryNetVariant_destroyTable");
    const uintptr_t copyWitness = signatures.resolve("InventoryNetVariant_copyWitness");
    require(image.pageAddress(target.place + abi::InventoryRequest_placeCopyPageOffset, target.place + abi::InventoryRequest_placeCopyLoadOffset) == copy &&
        image.pageAddress(target.swap + abi::InventoryRequest_swapCopyPageOffset, target.swap + abi::InventoryRequest_swapCopyLoadOffset) == copy &&
        image.pageAddress(copyWitness + abi::InventoryRequest_copyWitnessPageOffset, copyWitness + abi::InventoryRequest_copyWitnessLoadOffset) == copy &&
        image.pageAddress(target.destroyAction + abi::InventoryRequest_actionDestroyPageOffset, target.destroyAction + abi::InventoryRequest_actionDestroyLoadOffset) == destroy &&
        image.pageAddress(placeDelete + abi::InventoryRequest_actionDestroyPageOffset, placeDelete + abi::InventoryRequest_actionDestroyLoadOffset) == destroy &&
        image.pageAddress(swapDelete + abi::InventoryRequest_actionDestroyPageOffset, swapDelete + abi::InventoryRequest_actionDestroyLoadOffset) == destroy,
        "物品请求栈标识所有权已变化");
    const uintptr_t copyId = image.pointer(copy);
    const uintptr_t destroyId = image.pointer(destroy);
    constexpr uint32_t returnInstruction = 0xd65f03c0;
    constexpr uint32_t loadNetworkId = 0xb9400048U, storeNetworkId = 0xb9000028U, returnVariantStorage = 0xaa0103e0U;
    require(image.instruction(copyId) == loadNetworkId && image.instruction(copyId + 4) == storeNetworkId &&
        image.instruction(copyId + 8) == returnInstruction && image.instruction(destroyId) == returnVariantStorage &&
        image.instruction(image.branch(destroyId + 4, false)) == returnInstruction,
        "物品请求栈标识存储已变化");
    constexpr uint32_t swapMode = 0x00000102;
    const uintptr_t modeConstant = image.pageAddress(target.swap + abi::InventoryRequest_swapModePageOffset, target.swap + abi::InventoryRequest_swapModeLoadOffset);
    require(image.contains(modeConstant, sizeof(uint32_t)) &&
        field<uint32_t>(reinterpret_cast<const void*>(modeConstant), 0) == swapMode &&
        image.contains(target.counter, sizeof(int32_t), PF_R | PF_W) &&
        image.pageAddress(target.advanceId, target.advanceId + 4) == target.counter,
        "物品请求计数器或交换模式已变化");
    signatures.resolve("InventoryRequest_containerNamesWitness");
    const uintptr_t uiOwner = signatures.resolve("InventoryPresentation_openOwnerWitness");
    const uintptr_t uiBranch = signatures.resolve("InventoryPresentation_openBranch");
    const uintptr_t playerTable = signatures.resolve("LocalPlayer_vtableAddressPoint");
    require(uiBranch == uiOwner + abi::InventoryPresentation_branchOffset &&
        target.uiCall == uiBranch + abi::InventoryPresentation_callOffset &&
        image.pointer(playerTable + abi::InventoryPresentation_openVirtualSlot * sizeof(uintptr_t)) == target.uiMethod,
        "背包会话的界面呈现入口已变化");
    const uintptr_t openTable = signatures.resolve("InventoryInteract_addressPoint");
    const uintptr_t closeTable = signatures.resolve("InventoryClose_addressPoint");
    require(image.instruction(image.pointer(openTable)) == returnInstruction &&
        image.instruction(image.pointer(closeTable)) == returnInstruction,
        "背包开关包的析构已变化");
    return target;
}

void NativeInventoryRequest::install(Signatures& signatures, HookManager& hooks) {
    if (ready()) return;
    targets = resolve(signatures);
    inventoryHook = this;
    hooks.install(targets.send, reinterpret_cast<void*>(captureSender), &original);
    hooks.instrument(targets.uiCall, reinterpret_cast<void*>(inventoryPresentation));
    installed.store(true, std::memory_order_release);
}

void NativeInventoryRequest::beginFrame() { frame = {.observing = ready()}; }
bool NativeInventoryRequest::hasSender() const { return frame.sender && !frame.multiple; }
void NativeInventoryRequest::endFrame() { frame = {}; }

void NativeInventoryRequest::sendPacket(const void* packet) const {
    assert(hasSender());
    reinterpret_cast<NativeSend>(__atomic_load_n(&original, __ATOMIC_ACQUIRE))(frame.sender, packet);
}

void NativeInventoryRequest::capture(void* sender, const void* packet) {
    if (frame.observing) {
        if (frame.sender && frame.sender != sender) frame.multiple = true;
        frame.sender = sender;
    }
    if (packetObserver && packet) packetObserver(packet);
    reinterpret_cast<NativeSend>(__atomic_load_n(&original, __ATOMIC_ACQUIRE))(sender, packet);
}

void NativeInventoryRequest::present(DobbyRegisterContext& context) {
    if (context.general.regs.x8 != targets.uiMethod) return;
    const void* capture = reinterpret_cast<const void*>(context.general.regs.x19);
    const uint8_t id = field<uint8_t>(capture, abi::InventoryPresentation_windowOffset);
    const uint8_t type = field<uint8_t>(capture, abi::InventoryPresentation_typeOffset);
    const void* player = field<const void*>(capture, abi::InventoryPresentation_playerOffset);
    if (type != net::playerInventoryWindowType || reinterpret_cast<uintptr_t>(player) != context.general.regs.x0) return;
    if (presentation(id, player))
        context.general.regs.x8 = reinterpret_cast<uintptr_t>(acceptedInventoryPresentation);
}

bool NativeInventoryRequest::open(void* player) {
    assert(hasSender());
    if (!hasActorComponent(player, abi::PlayerFacts_runtimeHash)) return false;
    const uint64_t runtimeId = reinterpret_cast<uint64_t(*)(const void*)>(targets.runtimeId)(player);
    alignas(16) std::array<unsigned char, abi::InventoryInteract_packetBytes> packet{};
    reinterpret_cast<NativeCall>(targets.open)(packet.data());
    packet[abi::InventoryInteract_actionOffset] = abi::InventoryInteract_openAction;
    std::memcpy(packet.data() + abi::InventoryInteract_runtimeOffset, &runtimeId, sizeof(runtimeId));
    reinterpret_cast<NativeSend>(__atomic_load_n(&original, __ATOMIC_ACQUIRE))(frame.sender, packet.data());
    return true;
}

void NativeInventoryRequest::close(uint8_t window) {
    assert(hasSender());
    alignas(16) std::array<unsigned char, abi::InventoryClose_packetBytes> packet{};
    reinterpret_cast<NativeCall>(targets.close)(packet.data());
    packet[abi::InventoryClose_windowOffset] = window;
    packet[abi::InventoryClose_typeOffset] = net::playerInventoryWindowType;
    packet[abi::InventoryClose_serverOffset] = 0;
    reinterpret_cast<NativeSend>(__atomic_load_n(&original, __ATOMIC_ACQUIRE))(frame.sender, packet.data());
}

void NativeInventoryRequest::submit(const Transactions::Transfer& transfer, const Transactions::Submission& submission,
    const std::function<bool()>& current) {
    assert(hasSender());
    if (!current()) return;
    constexpr int32_t initialId = -1;
    constexpr int32_t step = 2;
    // The stock advance method normalizes its initial nonnegative counter before subtracting two.
    const int32_t counter = std::min(field<int32_t>(reinterpret_cast<void*>(targets.counter), 0), initialId);
    if ((static_cast<uint32_t>(counter) & 1U) == 0 || counter < std::numeric_limits<int32_t>::min() + step)
        throw Error("inventory_request_id", "游戏物品请求序号无效");
    RequestId id{targets.idTable, 0};
    reinterpret_cast<NativeCall>(targets.advanceId)(&id);
    assert(id.value == counter - step);

    EngineAllocation action(targets, abi::InventoryRequest_actionBytes);
    constructAction(targets, action, transfer);
    EngineAllocation data(targets, abi::InventoryRequest_dataBytes);
    reinterpret_cast<NativeCall>(targets.makeData)(data.get());
    data.constructed(targets.destroyData);
    reinterpret_cast<void(*)(void*, const RequestId*)>(targets.assignId)(data.get(), &id);
    attach(targets, data.get(), abi::InventoryRequest_actionVectorOffset, action);

    EngineAllocation batch(targets, sizeof(PointerVector));
    const PointerVector empty{};
    std::memcpy(batch.get(), &empty, sizeof(empty));
    batch.constructed(targets.destroyBatch);
    attach(targets, batch.get(), 0, data);
    const RequestPacket packet(targets, batch);
    if (!current()) return;
    if (!submission.arm({id.value}, Transactions::Clock::now())) return;
    reinterpret_cast<NativeSend>(__atomic_load_n(&original, __ATOMIC_ACQUIRE))(frame.sender, packet.bytes.data());
}

bool NativeInventoryRequest::submitAnvilInput(uint16_t sourceSlot, uint8_t count, int32_t stackId, int32_t& requestIdOut) {
    assert(hasSender());
    assert(sourceSlot < Transactions::Position::playerSlots);
    assert(count > 0 && stackId > 0);
    constexpr int32_t initialId = -1;
    constexpr int32_t step = 2;
    const int32_t counter = std::min(field<int32_t>(reinterpret_cast<void*>(targets.counter), 0), initialId);
    if ((static_cast<uint32_t>(counter) & 1U) == 0 || counter < std::numeric_limits<int32_t>::min() + step)
        throw Error("inventory_request_id", "游戏物品请求序号无效");
    RequestId id{targets.idTable, 0};
    reinterpret_cast<NativeCall>(targets.advanceId)(&id);

    const net::StackContainer srcGroup = sourceSlot < Transactions::Position::hotbarSlots
        ? net::StackContainer::Hotbar : net::StackContainer::Inventory;
    const RequestSlot source(srcGroup, static_cast<uint8_t>(sourceSlot), stackId);
    const RequestSlot destination(net::StackContainer::AnvilInput, 1U, 0);
    EngineAllocation action(targets, abi::InventoryRequest_actionBytes);
    reinterpret_cast<void(*)(void*, uint8_t, const void*, const void*)>(targets.place)(
        action.get(), count, source.bytes.data(), destination.bytes.data());
    action.constructed(targets.destroyAction);

    EngineAllocation data(targets, abi::InventoryRequest_dataBytes);
    reinterpret_cast<NativeCall>(targets.makeData)(data.get());
    data.constructed(targets.destroyData);
    reinterpret_cast<void(*)(void*, const RequestId*)>(targets.assignId)(data.get(), &id);
    attach(targets, data.get(), abi::InventoryRequest_actionVectorOffset, action);

    EngineAllocation batch(targets, sizeof(PointerVector));
    const PointerVector empty{};
    std::memcpy(batch.get(), &empty, sizeof(empty));
    batch.constructed(targets.destroyBatch);
    attach(targets, batch.get(), 0, data);
    const RequestPacket packet(targets, batch);

    requestIdOut = id.value;
    reinterpret_cast<NativeSend>(__atomic_load_n(&original, __ATOMIC_ACQUIRE))(frame.sender, packet.bytes.data());
    return true;
}

}
