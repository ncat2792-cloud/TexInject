#pragma once

#include "EngineTypes.h"
#include "services/PlayerActions.h"
#include <atomic>

namespace infinite::game {

class Signatures;
class InventoryReader;
class NativeInventoryRequest;
class PlayerEnvironment;

class NativeBlockUse {
public:
    NativeBlockUse(InventoryReader& inventory, PlayerEnvironment& environment, NativeInventoryRequest& sender)
        : inventory(inventory), environment(environment), sender(sender) {}
    struct Targets {
        uintptr_t factory, packetConstructor, packetDestructor, transactionDestructor;
        uintptr_t setItem, setBlock, selectedItem, position;
    };
    static Targets resolve(Signatures& signatures);
    void install(Signatures& signatures);
    bool ready() const { return installed.load(std::memory_order_acquire); }
    PlayerActions::Result place(void* player, void* client, const PlayerActions::Request& request,
        const std::function<bool()>& current) const;
    bool useAir(void* player, uint8_t slot, int32_t networkId) const;

private:
    Targets targets{};
    std::atomic<bool> installed{false};
    InventoryReader& inventory;
    PlayerEnvironment& environment;
    NativeInventoryRequest& sender;
};

}
