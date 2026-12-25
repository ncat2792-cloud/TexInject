#include "NativeBuildingRpc.h"
#include "NativeInventoryRequest.h"
#include "ActorComponents.h"
#include "Signatures.h"
#include "generated/Layout.h"
#include "platform/net/BuildingRpc.h"
#include "core/Json.h"
#include <array>
#include <cassert>
#include <memory>

namespace infinite::game {
namespace {
using NativeCall = void(*)(void*);

class Packet {
public:
    explicit Packet(const NativeBuildingRpc::Targets& targets)
        : destroy(reinterpret_cast<NativeCall>(targets.destroy)) {
        reinterpret_cast<NativeCall>(targets.base)(bytes.data());
        std::memcpy(bytes.data(), &targets.table, sizeof(targets.table));
    }
    void setPayload(const NativeBuildingRpc::Targets& targets, std::string_view payload) {
        reinterpret_cast<void(*)(void*, const char*, size_t)>(targets.payload)(
            bytes.data() + abi::BuildingRpc_payloadOffset, payload.data(), payload.size());
        const uint32_t type = abi::BuildingRpc_requestType;
        std::memcpy(bytes.data() + abi::BuildingRpc_typeOffset, &type, sizeof(type));
    }
    ~Packet() { destroy(bytes.data()); }
    Packet(const Packet&) = delete;
    Packet& operator=(const Packet&) = delete;
    const void* get() const { return bytes.data(); }

private:
    NativeCall destroy;
    alignas(16) std::array<unsigned char, abi::BuildingRpc_packetBytes> bytes{};
};
}

NativeBuildingRpc::Targets NativeBuildingRpc::resolve(Signatures& signatures) {
    const Targets target{signatures.resolve("BuildingRpc_baseCtor"), signatures.resolve("BuildingRpc_payloadCtor"),
        signatures.resolve("BuildingRpc_completeDestructor"), signatures.resolve("BuildingRpc_packetAddressPoint")};
    const Image& image = signatures.image();
    const uintptr_t stock = signatures.resolve("BuildingRpc_stockSendWitness");
    const uintptr_t factory = signatures.resolve("BuildingRpc_factoryWitness");
    const uintptr_t query = signatures.resolve("BuildingRpc_localIdQueryWitness");
    const uintptr_t uid = signatures.resolve("BuildingRpc_uniqueIdWitness");
    if (image.branch(factory + abi::BuildingRpc_factoryBaseCall) != target.base ||
        image.branch(stock + abi::BuildingRpc_stockBaseCall) != target.base ||
        image.branch(stock + abi::BuildingRpc_stockPayloadCall) != target.payload ||
        image.branch(query + abi::BuildingRpc_queryUidCall) != uid ||
        image.branch(uid + abi::BuildingRpc_uidComponentCall) != signatures.resolve("PlayerFacts_uidComponent"))
        throw Error("game_signature", "建筑 RPC 构造和角色身份关系已变化");
    const uintptr_t baseTable = signatures.resolve("BuildingRpc_baseAddressPoint");
    if (image.pageAddress(target.base + abi::BuildingRpc_baseTablePage, target.base + abi::BuildingRpc_baseTableLoad) != baseTable ||
        image.pageAddress(stock + abi::BuildingRpc_stockTablePage, stock + abi::BuildingRpc_stockTableLoad) != target.table ||
        image.pageAddress(factory + abi::BuildingRpc_factoryTablePage, factory + abi::BuildingRpc_factoryTableLoad) != target.table ||
        image.pageAddress(target.destroy + abi::BuildingRpc_destroyTablePage, target.destroy + abi::BuildingRpc_destroyTableLoad) != target.table)
        throw Error("game_signature", "建筑 RPC 虚表构造关系已变化");
    const std::array<std::pair<size_t, const char*>, 4> slots{{
        {0, "BuildingRpc_completeDestructor"}, {2, "BuildingRpc_id"},
        {abi::BuildingRpc_writerSlot, "BuildingRpc_writer"}, {abi::BuildingRpc_modeSlot, "BuildingRpc_mode"}}};
    for (const std::pair<size_t, const char*>& slot : slots)
        if (image.pointer(target.table + slot.first * sizeof(uintptr_t)) != signatures.resolve(slot.second))
            throw Error("game_signature", "建筑 RPC 序列化虚表槽已变化");
    constexpr uint32_t baseIdInstruction = 0x528029a0, returnInstruction = 0xd65f03c0;
    const uintptr_t baseId = image.pointer(baseTable + abi::BuildingRpc_baseIdSlot * sizeof(uintptr_t));
    if (image.instruction(baseId) != baseIdInstruction || image.instruction(baseId + sizeof(uint32_t)) != returnInstruction)
        throw Error("game_signature", "建筑 RPC 基类包类型已变化");
    const uintptr_t allocateBridge = image.branch(target.payload + abi::BuildingRpc_payloadAllocateCall);
    const uintptr_t freeBridge = image.branch(target.destroy + abi::BuildingRpc_destroyFreeBranch, false);
    if (image.branch(allocateBridge, false) != signatures.resolve("InventoryRequest_allocate") ||
        image.branch(freeBridge, false) != signatures.resolve("InventoryRequest_deallocate"))
        throw Error("game_signature", "建筑 RPC 分配与析构所有权已变化");
    return target;
}

void NativeBuildingRpc::install(Signatures& signatures) {
    if (ready()) return;
    targets = resolve(signatures);
    installed.store(true, std::memory_order_release);
}

bool NativeBuildingRpc::send(void* player, std::span<const std::string> commands, std::string_view uuid,
    const std::function<bool(size_t, const std::function<void()>&)>& submit) {
    assert(ready());
    assert(player);
    if (!sender.hasSender()) return false;
    const std::optional<ActorComponent> component = actorComponent(player, abi::PlayerFacts_uidHash);
    if (!component) return false;
    const int64_t uid = field<int64_t>(actorComponentData(*component, sizeof(int64_t)), 0);
    if (uid == -1) return false;
    assert(!commands.empty() && commands.size() <= 512);
    std::vector<std::unique_ptr<Packet>> packets;
    packets.reserve(commands.size());
    for (size_t index = 0; index < commands.size(); ++index) {
        const std::string_view packetUuid = index + 1 == commands.size() ? uuid : net::buildingSilentUuid;
        const std::string payload = net::buildingCommand(uid, commands[index], packetUuid);
        std::unique_ptr<Packet> packet = std::make_unique<Packet>(targets);
        packet->setPayload(targets, payload);
        packets.push_back(std::move(packet));
    }
    const auto transmit = [this, &packets] {
        for (const std::unique_ptr<Packet>& packet : packets) sender.sendPacket(packet->get());
    };
    return submit(packets.size(), transmit);
}

}
