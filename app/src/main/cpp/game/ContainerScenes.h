#pragma once

#include "GameUpdate.h"
#include "WorldSession.h"
#include "generated/Layout.h"
#include "services/ChestDiscovery.h"
#include <dobby.h>

namespace infinite::game {
class InventoryReader;
class InventoryTransactionPort;

class ContainerScenes {
public:
    static constexpr uint8_t anvilContainerType = 5;
    struct Owner { void* object = nullptr; void* control = nullptr; };
    struct Targets {
        uintptr_t enter, leave, pushSite, push;
        uintptr_t close, closeCaller, release;
        uintptr_t sceneTable, sceneControl, controllerTable, controllerControl;
        uintptr_t clientTable, stackTable, getStack, top, pop;
        uintptr_t anvilScreenTable, anvilManagerTable;
        uintptr_t anvilNameHandler, anvilResultHandler, anvilInputGetter, anvilTick;
        uintptr_t stringCtor, deallocate;
    };
    explicit ContainerScenes(WorldSession& worlds) : worlds(worlds) {}
    static Targets resolve(Signatures& signatures);
    void install(Signatures& signatures, HookManager& hooks);
    bool ready() const { return installed.load(std::memory_order_acquire); }
    bool arm(uint64_t world, chest::Location location, void* player, const InventoryTransactionPort& inventory,
        uint8_t containerType = abi::ContainerRead_chestType);
    bool held() const;
    bool heldAnvil() const;
    bool anvilInputOccupied(const InventoryReader& reader) const;
    bool anvilPreviewReady(const InventoryReader& reader, std::string_view expectedName, int64_t expectedMapUuid) const;
    void tickHeldAnvil() const;
    bool renameHeldAnvil(std::string_view name) const;
    bool takeHeldAnvilResult() const;
    void retire(bool close);
    bool pop(void* client, void* player, const chest::Location& target);
    bool visible(void* client, void* player, const chest::Location& target);
    void enter(DobbyRegisterContext& context);
    void leave();
    void push(DobbyRegisterContext& context);
    void pushScreen(void* stack, Owner* scenePtr, bool flush);
    void close(void* helper, void* controller, uintptr_t caller);
private:
    bool valid(Owner owner, uintptr_t table, uintptr_t control) const;
    std::optional<Owner> controller(Owner scene) const;
    std::optional<Owner> anvilController(Owner scene) const;
    void* anvilManager(Owner anvil) const;
    bool visitTop(void* client, void* player, const chest::Location& target, bool pop);
    WorldSession& worlds;
    Targets targets{};
    std::atomic<bool> installed{false};
    void* originalClose = nullptr;
    void* originalPushScreen = nullptr;
    uint64_t world = 0;
    chest::Location location{};
    void* player = nullptr;
    uint8_t armedType = abi::ContainerRead_chestType;
    uint8_t sceneType = abi::ContainerRead_chestType;
    bool armed = false;
    const InventoryTransactionPort* inventory = nullptr;
    Owner scene;
    std::mutex closedMutex;
    std::map<void*, void*> closedControllers;
};

}
