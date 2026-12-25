#include "ContainerReader.h"
#include "core/Json.h"
#include "generated/Layout.h"
#include "platform/net/ItemStackResponse.h"
#include <cassert>

namespace infinite::game {
namespace {

// Nontrivial return values use the game's X8 shared/weak-owner ABI.
struct EngineOwner {
    const void* object = nullptr;
    void* control = nullptr;
    ~EngineOwner() {}
};
static_assert(sizeof(EngineOwner) == 16);

class WeakOwner {
public:
    WeakOwner(EngineOwner owner, uintptr_t release) : owner(owner), release(release) {}
    ~WeakOwner() {
        if (owner.control) reinterpret_cast<void(*)(void*)>(release)(owner.control);
    }
    WeakOwner(const WeakOwner&) = delete;
    WeakOwner& operator=(const WeakOwner&) = delete;
    EngineOwner owner;
private:
    uintptr_t release;
};

class SharedOwner {
public:
    SharedOwner(EngineOwner owner, uintptr_t release) : owner(owner), release(release) {}
    ~SharedOwner() {
        if (owner.control) reinterpret_cast<void(*)(EngineOwner*)>(release)(&owner);
    }
    SharedOwner(const SharedOwner&) = delete;
    SharedOwner& operator=(const SharedOwner&) = delete;
    EngineOwner owner;
private:
    uintptr_t release;
};

bool modelMatches(const EngineOwner& owner, uintptr_t table, uintptr_t capacity, uint16_t slots) {
    return owner.object && owner.control && field<uintptr_t>(owner.object, 0) == table &&
        reinterpret_cast<size_t(*)(const void*)>(capacity)(owner.object) == slots;
}

void requireSlot(const Image& image, uintptr_t table, unsigned slot, uintptr_t target) {
    if (image.pointer(table + slot * sizeof(uintptr_t)) != target)
        throw Error("game_signature", "容器模型虚表关系已变化");
}

}

ContainerReader::Targets ContainerReader::resolve(Signatures& signatures) {
    const Targets target{
        .weakGet = signatures.resolve("ChestPager_managerWeakGet"),
        .weakLock = signatures.resolve("ChestPager_managerWeakLock"),
        .weakRelease = signatures.resolve("ChestPager_managerWeakRelease"),
        .sharedRelease = signatures.resolve("ChestPager_releaseScene"),
        .managerTable = signatures.resolve("ChestPager_managerTable"),
        .window = signatures.resolve("ChestPager_managerWindow"),
        .type = signatures.resolve("ChestPager_managerType"),
        .member = signatures.resolve("ChestPager_memberLookup"),
        .levelTable = signatures.resolve("ChestPager_levelModelTable"),
        .cursorTable = signatures.resolve("ChestPager_cursorModelTable"),
        .capacity = signatures.resolve("ChestPager_memberCapacity"),
        .slot = signatures.resolve("ChestPager_memberSlot"),
    };
    const Image& image = signatures.image();
    requireSlot(image, target.managerTable, abi::ContainerRead_windowSlot, target.window);
    requireSlot(image, target.managerTable, abi::ContainerRead_typeSlot, target.type);
    requireSlot(image, target.managerTable, abi::ContainerRead_membersSlot,
        signatures.resolve("ChestPager_managerMembers"));
    for (uintptr_t table : {target.levelTable, target.cursorTable}) {
        requireSlot(image, table, abi::ContainerRead_capacitySlot, target.capacity);
        requireSlot(image, table, abi::ContainerRead_itemSlot, target.slot);
    }
    return target;
}

void ContainerReader::install(Signatures& signatures) {
    if (ready()) return;
    targets = resolve(signatures);
    installed.store(true, std::memory_order_release);
}

ContainerReader::~ContainerReader() { reset(); }

void ContainerReader::reset() {
    if (retainedWeak) reinterpret_cast<void(*)(void*)>(targets.weakRelease)(retainedWeak);
    retainedWeak = nullptr;
    opening = 0;
}

const void* ContainerReader::Borrowed::slot(uint16_t index) const {
    assert(index < capacity);
    return reinterpret_cast<const void*(*)(const void*, int)>(getSlot)(model, index);
}

const void* ContainerReader::Borrowed::cursorStack() const {
    return reinterpret_cast<const void*(*)(const void*, int)>(getSlot)(cursor, 0);
}

bool ContainerReader::visit(void* player, uint64_t next, uint8_t window, uint16_t capacity,
    const std::function<void(const Borrowed&)>& visitor) {
    assert(ready() && player && next != 0);
    assert(capacity == abi::ContainerRead_singleSlots || capacity == abi::ContainerRead_doubleSlots);
    if (opening != next) {
        reset();
        opening = next;
    }
    WeakOwner weak(reinterpret_cast<EngineOwner(*)(const void*, uint32_t)>(targets.weakGet)(player, 0), targets.weakRelease);
    if (!weak.owner.object || !weak.owner.control) return false;
    if (retainedWeak && retainedWeak != weak.owner.control) return false;
    const EngineOwner locked{weak.owner.object, reinterpret_cast<void*(*)(void*)>(targets.weakLock)(weak.owner.control)};
    const SharedOwner manager(locked, targets.sharedRelease);
    if (!manager.owner.control || field<uintptr_t>(manager.owner.object, 0) != targets.managerTable) return false;
    if (reinterpret_cast<uint8_t(*)(const void*)>(targets.type)(manager.owner.object) != abi::ContainerRead_chestType ||
        reinterpret_cast<uint8_t(*)(const void*)>(targets.window)(manager.owner.object) != window) return false;

    constexpr uint8_t cursorContainer = 60;
    const SharedOwner chest(reinterpret_cast<EngineOwner(*)(const void*, uint32_t)>(targets.member)(
        manager.owner.object, static_cast<uint8_t>(net::StackContainer::Chest)), targets.sharedRelease);
    const SharedOwner cursor(reinterpret_cast<EngineOwner(*)(const void*, uint32_t)>(targets.member)(
        manager.owner.object, cursorContainer), targets.sharedRelease);
    if (!modelMatches(chest.owner, targets.levelTable, targets.capacity, capacity) ||
        !modelMatches(cursor.owner, targets.cursorTable, targets.capacity, 1)) return false;
    if (!retainedWeak) {
        retainedWeak = weak.owner.control;
        weak.owner.control = nullptr;
    }
    visitor({chest.owner.object, cursor.owner.object, capacity, targets.slot});
    return true;
}

}
