#include "ContainerScenes.h"
#include "EngineTypes.h"
#include "InventoryReader.h"
#include "InventoryTransactionPort.h"
#include "generated/Layout.h"
#include <cassert>
#include <climits>
#include <elf.h>

namespace infinite::game {
namespace {
ContainerScenes* scenes = nullptr;
struct Dispatch { unsigned depth = 0; bool owned = false; chest::Position position{}; };
thread_local Dispatch dispatch;
struct ReturnedOwner { void* object; void* control; ~ReturnedOwner() {} };
struct StackBorrow { ReturnedOwner alive; void* stack; ~StackBorrow() {} };
struct GameString {
    alignas(8) std::array<uint8_t, 24> bytes{};
    uintptr_t release = 0;
    GameString(uintptr_t ctor, uintptr_t freeFn, std::string_view value) : release(freeFn) {
        reinterpret_cast<void(*)(void*, const char*, size_t)>(ctor)(bytes.data(), value.data(), value.size());
    }
    GameString(const GameString&) = delete;
    GameString& operator=(const GameString&) = delete;
    ~GameString() {
        if ((bytes[0] & 1U) == 0) return;
        uintptr_t buffer = 0;
        std::memcpy(&buffer, bytes.data() + 16, sizeof(buffer));
        reinterpret_cast<void(*)(void*)>(release)(reinterpret_cast<void*>(buffer));
    }
};
static_assert(sizeof(ReturnedOwner) == 16 && sizeof(StackBorrow) == 24);
void enterHook(void*, DobbyRegisterContext* context) { scenes->enter(*context); }
void leaveHook(void*, DobbyRegisterContext*) { scenes->leave(); }
void pushHook(void*, DobbyRegisterContext* context) { scenes->push(*context); }
void pushScreenHook(void* stack, ContainerScenes::Owner* scenePtr, bool flush) {
    scenes->pushScreen(stack, scenePtr, flush);
}
void skipPush(void*, ContainerScenes::Owner*, bool) {}
void requireSlot(const Image& image, uintptr_t table, unsigned slot, uintptr_t expected) {
    if (image.pointer(table + slot * sizeof(uintptr_t)) != expected)
        throw Error("game_signature", "箱子场景虚表关系已变化");
}
}

extern "C" __attribute__((visibility("hidden"))) void InfiniteChestCloseBridge(void* helper);
extern "C" __attribute__((used, visibility("hidden")))
void InfiniteChestCloseDispatch(void* helper, void* controller, uintptr_t caller) {
    scenes->close(helper, controller, caller);
}
#if defined(__aarch64__)
asm(".pushsection .text.InfiniteChestCloseBridge,\"ax\",%progbits\n"
    ".p2align 2\n.hidden InfiniteChestCloseBridge\n.global InfiniteChestCloseBridge\n"
    ".type InfiniteChestCloseBridge, %function\nInfiniteChestCloseBridge:\n"
    "mov x1, x19\nmov x2, x30\nb InfiniteChestCloseDispatch\n"
    ".size InfiniteChestCloseBridge, .-InfiniteChestCloseBridge\n.popsection\n");
#endif

ContainerScenes::Targets ContainerScenes::resolve(Signatures& signatures) {
    const Targets target{
        .enter = signatures.resolve("ChestPager_openDispatch"),
        .leave = signatures.resolve("ChestPager_afterOpenDispatch"),
        .pushSite = signatures.resolve("ChestPager_pushSite"),
        .push = signatures.resolve("ChestPager_scenePush"),
        .close = signatures.resolve("ChestPager_closeHelper"),
        .closeCaller = signatures.resolve("ChestPager_closeCaller"),
        .release = signatures.resolve("ChestPager_releaseScene"),
        .sceneTable = signatures.resolve("ChestPager_sceneTable"),
        .sceneControl = signatures.resolve("ChestPager_sceneControlTable"),
        .controllerTable = signatures.resolve("ChestPager_controllerTable"),
        .controllerControl = signatures.resolve("ChestPager_controllerControlTable"),
        .clientTable = signatures.resolve("ChestPager_visibleClientTable"),
        .stackTable = signatures.resolve("ChestPager_visibleStackTable"),
        .getStack = signatures.resolve("ChestPager_visibleStackGet"),
        .top = signatures.resolve("ChestPager_visibleStackTop"),
        .pop = signatures.resolve("ChestPager_visibleStackPop"),
        .anvilScreenTable = signatures.resolve("Anvil_screenTable"),
        .anvilManagerTable = signatures.resolve("Anvil_managerTable"),
        .anvilNameHandler = signatures.resolve("Anvil_nameHandler"),
        .anvilResultHandler = signatures.resolve("Anvil_resultHandler"),
        .anvilInputGetter = signatures.resolve("Anvil_inputGetter"),
        .anvilTick = signatures.image().pointer(
            signatures.resolve("Anvil_screenTable") + abi::HotbarSelection_tickVirtualSlot * sizeof(uintptr_t)),
        .stringCtor = signatures.resolve("BuildingRpc_payloadCtor"),
        .deallocate = signatures.resolve("InventoryRequest_deallocate"),
    };
    const Image& image = signatures.image();
    requireSlot(image, target.clientTable, abi::Hud_clientStackSlot, target.getStack);
    requireSlot(image, target.stackTable, abi::Hud_stackTopSlot, target.top);
    requireSlot(image, target.stackTable, abi::ChestScene_pushSlot, target.push);
    requireSlot(image, target.stackTable, abi::ChestScene_popSlot, target.pop);
    const uintptr_t popOne = signatures.resolve("ChestPager_visiblePopOneWitness");
    const uintptr_t popBody = signatures.resolve("ChestPager_visibleStackPopImpl");
    requireSlot(image, target.stackTable, abi::ChestScene_popOneSlot, popOne);
    requireSlot(image, target.controllerTable, abi::ChestScene_originSlot,
        signatures.resolve("ChestPager_visibleOriginWitness"));
    requireSlot(image, target.anvilScreenTable, abi::ChestScene_originSlot,
        signatures.resolve("Anvil_screenTargetWitness"));
    if (!image.contains(target.anvilTick, sizeof(uint32_t), PF_X))
        throw Error("game_signature", "铁砧控制器 tick 虚表槽无效");
    if (image.branch(target.closeCaller) != target.close ||
        image.branch(target.pop + abi::ChestScene_popCall) != popBody ||
        image.branch(popOne + abi::ChestScene_popOneCall) != popBody)
        throw Error("game_signature", "箱子关闭与场景弹出调用关系已变化");
    for (const char* name : {"ChestPager_sceneConstructor", "ChestPager_sceneControlConstructor",
            "ChestPager_controllerConstructor", "ChestPager_controllerControlConstructor"}) signatures.resolve(name);
    return target;
}

void ContainerScenes::install(Signatures& signatures, HookManager& hooks) {
    if (ready()) return;
    targets = resolve(signatures);
    scenes = this;
    hooks.install(targets.close, reinterpret_cast<void*>(InfiniteChestCloseBridge), &originalClose);
    hooks.install(targets.push, reinterpret_cast<void*>(pushScreenHook), &originalPushScreen);
    hooks.instrument(targets.enter, reinterpret_cast<void*>(enterHook));
    hooks.instrument(targets.leave, reinterpret_cast<void*>(leaveHook));
    hooks.instrument(targets.pushSite, reinterpret_cast<void*>(pushHook));
    installed.store(true, std::memory_order_release);
}

bool ContainerScenes::valid(Owner owner, uintptr_t table, uintptr_t control) const {
    return owner.object && owner.control && static_cast<unsigned char*>(owner.control) + abi::ChestScene_inPlaceObject == owner.object &&
        field<uintptr_t>(owner.object, 0) == table && field<uintptr_t>(owner.control, 0) == control &&
        field<int64_t>(owner.control, abi::ChestScene_strongOwners) >= 0;
}

std::optional<ContainerScenes::Owner> ContainerScenes::controller(Owner scene) const {
    if (!valid(scene, targets.sceneTable, targets.sceneControl)) return {};
    const void* view = field<const void*>(scene.object, abi::Hud_sceneViewOffset);
    if (!view) return {};
    const Owner value = field<Owner>(view, abi::Hud_viewControllerOffset);
    if (!valid(value, targets.controllerTable, targets.controllerControl)) return {};
    return value;
}

void* ContainerScenes::anvilManager(Owner anvil) const {
    void* manager = field<void*>(anvil.object, abi::Anvil_screenManagerOffset);
    if (!manager || field<uintptr_t>(manager, 0) != targets.anvilManagerTable) return nullptr;
    return manager;
}

std::optional<ContainerScenes::Owner> ContainerScenes::anvilController(Owner scene) const {
    if (!valid(scene, targets.sceneTable, targets.sceneControl)) return {};
    const void* view = field<const void*>(scene.object, abi::Hud_sceneViewOffset);
    if (!view) return {};
    const Owner value = field<Owner>(view, abi::Hud_viewControllerOffset);
    if (!value.object || !value.control ||
        field<uintptr_t>(value.object, 0) != targets.anvilScreenTable ||
        field<int64_t>(value.control, abi::ChestScene_strongOwners) < 0 ||
        !anvilManager(value)) return {};
    return value;
}

bool ContainerScenes::arm(uint64_t revision, chest::Location next, void* actor,
    const InventoryTransactionPort& port, uint8_t containerType) {
    assert(GameUpdate::active() && ready() && actor);
    assert(containerType == abi::ContainerRead_chestType || containerType == anvilContainerType);
    if (armed || scene.control || world != 0) return false;
    world = revision;
    location = next;
    player = actor;
    inventory = &port;
    armedType = containerType;
    sceneType = containerType;
    armed = true;
    return true;
}

bool ContainerScenes::held() const { assert(GameUpdate::active()); return scene.control != nullptr; }

bool ContainerScenes::heldAnvil() const {
    assert(GameUpdate::active());
    return scene.control != nullptr && sceneType == anvilContainerType && anvilController(scene).has_value();
}

bool ContainerScenes::anvilInputOccupied(const InventoryReader& reader) const {
    assert(GameUpdate::active());
    if (sceneType != anvilContainerType || !scene.control) return false;
    const std::optional<Owner> anvil = anvilController(scene);
    if (!anvil) return false;
    void* manager = anvilManager(*anvil);
    assert(manager);
    const void* stack = reinterpret_cast<const void*(*)(void*, int32_t)>(targets.anvilInputGetter)(manager, 0);
    return stack != nullptr && reader.itemId(stack).has_value();
}

bool ContainerScenes::anvilPreviewReady(const InventoryReader& reader, std::string_view expectedName,
    int64_t expectedMapUuid) const {
    assert(GameUpdate::active());
    if (sceneType != anvilContainerType || !scene.control || world != worlds.revision()) return false;
    const std::optional<Owner> anvil = anvilController(scene);
    if (!anvil) return false;
    void* manager = anvilManager(*anvil);
    if (!manager) return false;
    const uint32_t recipe = field<uint32_t>(manager, abi::Anvil_recipeOffset);
    if (recipe == 0 || recipe == UINT32_MAX) return false;
    const void* preview = static_cast<const unsigned char*>(manager) + abi::Anvil_previewOffset;
    const std::optional<InventoryReader::MapStackInfo> info = reader.stackMapInfo(preview);
    if (!info || info->displayName != expectedName) return false;
    return expectedMapUuid == -1 || info->mapUuid == expectedMapUuid;
}

void ContainerScenes::tickHeldAnvil() const {
    assert(GameUpdate::active());
    if (sceneType != anvilContainerType || !scene.control || world != worlds.revision()) return;
    const std::optional<Owner> anvil = anvilController(scene);
    if (!anvil) return;
    reinterpret_cast<uintptr_t(*)(void*)>(targets.anvilTick)(anvil->object);
}

bool ContainerScenes::renameHeldAnvil(std::string_view name) const {
    assert(GameUpdate::active() && !name.empty() && name.size() <= 22);
    if (sceneType != anvilContainerType || !scene.control || world != worlds.revision()) return false;
    const std::optional<Owner> anvil = anvilController(scene);
    if (!anvil) return false;
    const std::array<uintptr_t, 2> closure{{0, reinterpret_cast<uintptr_t>(anvil->object)}};
    const GameString text(targets.stringCtor, targets.deallocate, name);
    reinterpret_cast<void(*)(const void*, const void*)>(targets.anvilNameHandler)(closure.data(), text.bytes.data());
    return true;
}

bool ContainerScenes::takeHeldAnvilResult() const {
    assert(GameUpdate::active());
    if (sceneType != anvilContainerType || !scene.control || world != worlds.revision()) return false;
    const std::optional<Owner> anvil = anvilController(scene);
    if (!anvil) return false;
    const GameString group(targets.stringCtor, targets.deallocate, "anvil_result_items");
    reinterpret_cast<void(*)(void*, int32_t, const void*, int32_t)>(targets.anvilResultHandler)(
        anvil->object, INT_MAX, group.bytes.data(), 0);
    return true;
}

void ContainerScenes::enter(DobbyRegisterContext& context) {
    if (dispatch.depth) { ++dispatch.depth; return; }
    if (!ready() || !GameUpdate::active() || !armed) return;
    const void* capture = reinterpret_cast<const void*>(context.general.regs.x19);
    dispatch = {1, false, field<chest::Position>(capture, abi::ChestScene_dispatchPosition)};
    assert(inventory);
    const std::optional<uint8_t> window = inventory->containerWindow(world);
    dispatch.owned = world == worlds.revision() && location.contains(dispatch.position) &&
        window == field<uint8_t>(capture, abi::ChestScene_dispatchWindow) &&
        field<uint8_t>(capture, abi::ChestScene_dispatchType) == armedType &&
        field<void*>(capture, abi::ChestScene_dispatchPlayer) == player;
}

void ContainerScenes::leave() {
    if (dispatch.depth && --dispatch.depth == 0) dispatch = {};
}

void ContainerScenes::push(DobbyRegisterContext& context) {
    if (dispatch.depth != 1 || !dispatch.owned || !armed || scene.control ||
        context.general.regs.x8 != targets.push || world != worlds.revision()) return;
    const void* event = reinterpret_cast<const void*>(context.general.regs.x19);
    if (field<uint8_t>(event, abi::ChestScene_eventType) != armedType ||
        field<chest::Position>(event, abi::ChestScene_eventPosition) != dispatch.position) return;
    void* temporary = reinterpret_cast<void*>(context.general.regs.x1);
    const Owner value = field<Owner>(temporary, 0);
    if (armedType == anvilContainerType) {
        const std::optional<Owner> anvil = anvilController(value);
        if (!anvil || field<uint32_t>(anvil->object, abi::ChestScene_originKind) != 1 ||
            !location.contains(field<chest::Position>(anvil->object, abi::ChestScene_origin))) return;
    } else {
        const std::optional<Owner> current = controller(value);
        if (!current || field<uint32_t>(current->object, abi::ChestScene_originKind) != 1 ||
            !location.contains(field<chest::Position>(current->object, abi::ChestScene_origin)) ||
            field<void*>(current->object, abi::ChestScene_player) != player) return;
    }
    scene = value;
    sceneType = armedType;
    const Owner empty;
    std::memcpy(temporary, &empty, sizeof(empty));
    context.general.regs.x8 = reinterpret_cast<uintptr_t>(skipPush);
    armed = false;
}

void ContainerScenes::pushScreen(void* stack, Owner* scenePtr, bool flush) {
    // Anvil open dispatches through its own call site into SceneStack::pushScreen rather than ChestPager_pushSite.
    if (armed && armedType == anvilContainerType && !scene.control && scenePtr &&
        GameUpdate::active() && world == worlds.revision()) {
        const Owner value = *scenePtr;
        const std::optional<Owner> anvil = anvilController(value);
        if (anvil && field<uint32_t>(anvil->object, abi::ChestScene_originKind) == 1 &&
            location.contains(field<chest::Position>(anvil->object, abi::ChestScene_origin))) {
            scene = value;
            sceneType = anvilContainerType;
            *scenePtr = Owner{};
            armed = false;
            return;
        }
    }
    reinterpret_cast<void(*)(void*, Owner*, bool)>(__atomic_load_n(&originalPushScreen, __ATOMIC_ACQUIRE))(
        stack, scenePtr, flush);
}

void ContainerScenes::retire(bool closeNow) {
    assert(GameUpdate::active());
    armed = false;
    if (scene.control) {
        const std::optional<Owner> screen = sceneType == anvilContainerType
            ? anvilController(scene) : controller(scene);
        assert(screen);
        void* helper = field<void*>(screen->object, abi::ChestScene_closeHelper);
        assert(helper);
        {
            std::lock_guard lock(closedMutex);
            [[maybe_unused]] const bool inserted = closedControllers.emplace(screen->object, helper).second;
            assert(inserted);
        }
        if (closeNow && world == worlds.revision())
            reinterpret_cast<void(*)(void*)>(__atomic_load_n(&originalClose, __ATOMIC_ACQUIRE))(helper);
        reinterpret_cast<void(*)(Owner*)>(targets.release)(&scene);
        scene = {};
    }
    world = 0;
    player = nullptr;
    inventory = nullptr;
    armedType = abi::ContainerRead_chestType;
    sceneType = abi::ContainerRead_chestType;
}

void ContainerScenes::close(void* helper, void* controller, uintptr_t caller) {
    if (caller == targets.closeCaller + sizeof(uint32_t)) {
        std::lock_guard lock(closedMutex);
        const std::map<void*, void*>::iterator found = closedControllers.find(controller);
        if (found != closedControllers.end() && found->second == helper) {
            closedControllers.erase(found);
            return;
        }
    }
    reinterpret_cast<void(*)(void*)>(__atomic_load_n(&originalClose, __ATOMIC_ACQUIRE))(helper);
}

bool ContainerScenes::visitTop(void* client, void* actor, const chest::Location& target, bool remove) {
    assert(GameUpdate::active() && ready());
    if (field<uintptr_t>(client, 0) != targets.clientTable) return false;
    StackBorrow stack = reinterpret_cast<StackBorrow(*)(void*, uint32_t)>(targets.getStack)(client, 0);
    const std::unique_ptr<ReturnedOwner, void(*)(ReturnedOwner*)> releaseStack(&stack.alive,
        reinterpret_cast<void(*)(ReturnedOwner*)>(targets.release));
    if (!stack.alive.object || !stack.alive.control || !field<uint8_t>(stack.alive.object, 0) || !stack.stack) return false;
    if (field<uintptr_t>(stack.stack, 0) != targets.stackTable) return false;
    const std::array<uint32_t, 3> counts = field<std::array<uint32_t, 3>>(stack.stack, abi::Hud_stackCountsOffset);
    if (counts[0] == 0 || counts[1] != 0 || counts[2] != 0) return false;
    const std::array<uintptr_t, 2> entries = field<std::array<uintptr_t, 2>>(stack.stack, abi::ChestScene_stackVector);
    if (entries[0] == 0 || entries[1] < entries[0] ||
        entries[1] - entries[0] != static_cast<size_t>(counts[0]) * abi::ChestScene_entryBytes) return false;
    const Owner stable = field<Owner>(reinterpret_cast<const void*>(entries[1] - abi::ChestScene_entryBytes), abi::ChestScene_entryOwner);
    ReturnedOwner top = reinterpret_cast<ReturnedOwner(*)(void*, uint32_t)>(targets.top)(stack.stack, 0);
    const std::unique_ptr<ReturnedOwner, void(*)(ReturnedOwner*)> releaseTop(&top,
        reinterpret_cast<void(*)(ReturnedOwner*)>(targets.release));
    if (top.object != stable.object || top.control != stable.control) return false;
    const std::optional<Owner> current = controller({top.object, top.control});
    if (!current || field<uint32_t>(current->object, abi::ChestScene_originKind) != 1 ||
        !target.contains(field<chest::Position>(current->object, abi::ChestScene_origin)) ||
        field<void*>(current->object, abi::ChestScene_player) != actor) return false;
    if (remove) reinterpret_cast<void(*)(void*, int)>(targets.pop)(stack.stack, 1);
    return true;
}

bool ContainerScenes::pop(void* client, void* player, const chest::Location& target) { return visitTop(client, player, target, true); }
bool ContainerScenes::visible(void* client, void* player, const chest::Location& target) { return visitTop(client, player, target, false); }

}
