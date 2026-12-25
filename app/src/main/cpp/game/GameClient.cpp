#include "GameClient.h"
#include "generated/Layout.h"
#include "core/Json.h"

namespace infinite::game {

void GameClient::install(Signatures& signatures) {
    if (ready()) return;
    const auto primary = signatures.resolve("WorldRemote_primary");
    localPlayer = signatures.resolve("ClientInstance_getLocalPlayerForFishing");
    nativeLevel = signatures.resolve("ClientInstance_getFishingLevel");
    const auto& image = signatures.image();
    if (image.branch(nativeLevel + 4, false) != signatures.resolve("Minecraft_getFishingLevelWitness"))
        throw Error("game_signature", "世界读取调用关系已变化");
    const auto tree = image.instruction(primary + 24);
    if ((tree & 0xffc003ffU) != 0x91000008U)
        throw Error("game_signature", "主客户端树布局已变化");
    primaryTreeOffset = (tree >> 10U) & 0xfffU;
    installed.store(true, std::memory_order_release);
}

void* GameClient::primary(void* game) const {
    auto* sentinel = static_cast<unsigned char*>(game) + primaryTreeOffset;
    auto* selected = sentinel;
    for (auto* node = field<unsigned char*>(sentinel, 0); node; node = field<unsigned char*>(node, 0)) {
        if (!field<void*>(node, 0)) {
            if (field<uint8_t>(node, abi::WorldRemote_nodeKeyOffset) == 0) selected = node;
            break;
        }
    }
    auto* client = field<void*>(selected, abi::WorldRemote_nodeOwnerOffset);
    if (!client) return nullptr;
    const auto live = field<const uint8_t*>(client, abi::WorldRemote_ownerClientOffset);
    return live && *live ? client : nullptr;
}

void* GameClient::player(void* client) const {
    return client ? reinterpret_cast<void*(*)(void*)>(localPlayer)(client) : nullptr;
}

void* GameClient::level(void* client) const {
    return client ? reinterpret_cast<void*(*)(void*)>(nativeLevel)(client) : nullptr;
}

}
