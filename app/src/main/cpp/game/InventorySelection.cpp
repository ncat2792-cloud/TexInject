#include "InventorySelection.h"
#include "platform/net/InventoryWire.h"
#include "generated/Layout.h"
#include "services/ChestMemory.h"
#include <cassert>
#include <charconv>
#include <dobby.h>

namespace infinite::game {
namespace {
using net::InventoryWire;
using net::SlotMetadata;
InventorySelection* active;
constexpr int32_t hotbarSize = 9;
constexpr int32_t backpackSize = 27;
constexpr uint32_t inventorySize = hotbarSize + backpackSize;
constexpr size_t maxPacketBytes = 4 * 1024 * 1024;

// Only borrow the event id and std::function during dispatch. The game owns the event and its return storage.
void inventoryEvent(void*, DobbyRegisterContext* registers) {
    const uint32_t event = static_cast<uint32_t>(registers->general.regs.x0);
    active->observe(event, reinterpret_cast<const void*>(registers->general.regs.x1));
}
}

InventorySelection::Targets InventorySelection::resolve(Signatures& signatures) {
    const uintptr_t dispatch = signatures.resolve("NeEvent_OnClientEvent");
    const uintptr_t inventory = signatures.resolve("ShulkerUi_inventoryFactoryAddressPoint");
    const uintptr_t hotbar = signatures.resolve("ShulkerUi_hotbarFactoryAddressPoint");
    constexpr size_t invoke = abi::ShulkerUi_factoryInvokeVirtualSlot * sizeof(uintptr_t);
    const Image& image = signatures.image();
    if (image.pointer(inventory + invoke) != signatures.resolve("ShulkerUi_inventorySlotFactory") ||
        image.pointer(hotbar + invoke) != signatures.resolve("ShulkerUi_hotbarSlotFactory"))
        throw Error("game_signature", "背包点击事件的槽位工厂发生变化");
    return {dispatch, inventory, hotbar};
}

void InventorySelection::install(Signatures& signatures, HookManager& hooks) {
    if (installed) return;
    targets = resolve(signatures);
    active = this;
    hooks.instrument(targets.dispatch, reinterpret_cast<void*>(inventoryEvent));
    installed = true;
}

void InventorySelection::setEnabled(bool value) {
    std::lock_guard lock(mutex);
    enabled = value;
    slot = -1;
    ++change;
}

InventorySelection::Snapshot InventorySelection::snapshot() const {
    std::lock_guard lock(mutex);
    const uint64_t current = worlds.revision();
    return {current, change, current == world ? slot : -1, enabled};
}

bool InventorySelection::playerInventoryOpen(uint64_t revision) const {
    std::lock_guard lock(mutex);
    return historyWorld == revision && inventoryOpen;
}

void InventorySelection::startWorld(uint64_t revision) {
    if (historyWorld == revision) return;
    historyWorld = revision;
    ui.sequence = 0;
    server.sequence = 0;
    refill.sequence = 0;
    hotbar.sequence = 0;
    wireError.clear();
    inventoryOpen = false;
}

void InventorySelection::History::record(Event event) {
    rows[sequence % historyLimit] = event;
    ++sequence;
}

void InventorySelection::receive(uint64_t revision, uint32_t packet, std::string_view body) {
    assert(packet == ChestMemory::content || packet == ChestMemory::slot);
    std::lock_guard lock(mutex);
    if (worlds.revision() != revision) return;
    startWorld(revision);
    try {
        InventoryWire wire(body);
        constexpr uint32_t playerInventory = 0;
        if (wire.number() != playerInventory) return;
        if (body.size() >= maxPacketBytes) InventoryWire::invalid(); // The limit includes the packet ID.
        const uint32_t index = wire.number();
        if (packet == ChestMemory::content) {
            if (index != inventorySize) InventoryWire::invalid();
            for (uint32_t i = 0; i < inventorySize; ++i) wire.item();
            wire.container();
            if (!wire.empty()) InventoryWire::invalid();
            server.record({Stage::Replaced});
            return;
        }
        if (index >= inventorySize) InventoryWire::invalid();
        wire.container();
        const SlotMetadata item = wire.item();
        if (!wire.empty()) InventoryWire::invalid();
        server.record({Stage::SlotUpdated, static_cast<int32_t>(index), item.numericId, item.count, item.aux});
    } catch (const Error& error) {
        if (error.code != "inventory_wire") throw;
        wireError = error.code;
    }
}

std::string InventorySelection::serverError() const {
    std::lock_guard lock(mutex);
    if (historyWorld != worlds.revision()) return {};
    return wireError;
}

Json InventorySelection::events(std::string_view type, std::string_view worldRevision, std::string_view cursor) {
    const bool fromServer = type == "inventoryServer";
    const bool fromRefill = type == "hotbarRefill";
    const bool fromHotbar = type == "hotbarSelection";
    if (!fromServer && ((!fromRefill && !fromHotbar && type != "inventoryUi") || !ready()))
        throw Error("event_observer_unavailable", "event_observer_unavailable");
    uint64_t after = 0;
    if (!cursor.empty()) {
        const char* end = cursor.data() + cursor.size();
        const std::from_chars_result parsed = std::from_chars(cursor.data(), end, after);
        if (parsed.ec != std::errc{} || parsed.ptr != end) throw Error("script_argument", "背包事件序号无效");
    }
    Json result = object();
    std::array<Event, historyLimit> events{};
    uint64_t latest, dropped;
    {
        std::lock_guard lock(mutex);
        const uint64_t revision = worlds.revision();
        const std::string current = std::to_string(revision);
        setString(result.get(), "worldRevision", current);
        if (worldRevision != current) return result;
        startWorld(revision);
        const History* history = &ui;
        if (fromServer) history = &server;
        if (fromRefill) history = &refill;
        if (fromHotbar) history = &hotbar;
        latest = history->sequence;
        if (cursor.empty()) after = latest;
        if (after > latest) throw Error("script_argument", "背包事件序号超前");
        const uint64_t available = latest - after;
        dropped = available > historyLimit ? available - historyLimit : 0;
        after += dropped;
        for (uint64_t index = after; index < latest; ++index) events[index - after] = history->rows[index % historyLimit];
    }
    setString(result.get(), "sequence", std::to_string(latest));
    cJSON_AddNumberToObject(result.get(), "dropped", static_cast<double>(dropped));
    cJSON* rows = cJSON_AddArrayToObject(result.get(), "events");
    constexpr const char* stages[] = {"opened", "closed", "slotClicked", "replaced", "slotUpdated"};
    for (uint64_t index = after; index < latest; ++index) {
        const Event& event = events[index - after];
        Json row = object();
        setString(row.get(), "sequence", std::to_string(index + 1));
        if (event.stage == Stage::Selected) {
            cJSON_AddNumberToObject(row.get(), "previousSlot", event.previousSlot);
            cJSON_AddNumberToObject(row.get(), "slot", event.slot);
            const char* source = "automation";
            if (event.manual) source = "hud";
            setString(row.get(), "source", source);
            cJSON_AddItemToArray(rows, row.release());
            continue;
        }
        if (event.stage == Stage::Refilled) {
            cJSON_AddNumberToObject(row.get(), "fromSlot", event.previousSlot);
            cJSON_AddNumberToObject(row.get(), "toSlot", event.slot);
            cJSON_AddNumberToObject(row.get(), "count", event.count);
            cJSON_AddItemToArray(rows, row.release());
            continue;
        }
        setString(row.get(), "stage", stages[static_cast<size_t>(event.stage)]);
        if (event.slot >= 0) cJSON_AddNumberToObject(row.get(), "slot", event.slot);
        if (event.stage == Stage::SlotUpdated) {
            cJSON_AddBoolToObject(row.get(), "occupied", event.runtimeId != 0);
            cJSON_AddNumberToObject(row.get(), "count", event.count);
            if (event.runtimeId != 0) {
                cJSON_AddNumberToObject(row.get(), "runtimeId", event.runtimeId);
                cJSON_AddNumberToObject(row.get(), "aux", event.aux);
            }
        }
        cJSON_AddItemToArray(rows, row.release());
    }
    return result;
}

void InventorySelection::refilled(uint64_t revision, uint16_t from, uint16_t to, uint16_t count) {
    std::lock_guard lock(mutex);
    if (revision != worlds.revision()) return;
    startWorld(revision);
    refill.record({Stage::Refilled, to, 0, count, 0, from});
}

void InventorySelection::hotbarSelected(uint64_t revision, uint8_t from, uint8_t to, bool manual) {
    std::lock_guard lock(mutex);
    if (revision != worlds.revision()) return;
    startWorld(revision);
    hotbar.record({Stage::Selected, to, 0, 0, 0, from, manual});
}

void InventorySelection::observe(uint32_t event, const void* factory) {
    const bool clicked = event == abi::ShulkerUi_slotClickedEventId;
    const bool opening = event == abi::ShulkerUi_inventoryOpenEventId;
    const bool closing = event == abi::ShulkerUi_inventoryCloseEventId;
    if (!clicked && !opening && !closing && event != abi::ShulkerUi_screenPopEventId) return;
    const uint64_t revision = worlds.revision();
    const bool authorized = session.authorized();
    std::lock_guard lock(mutex);
    if (worlds.revision() != revision) return;
    startWorld(revision);
    if (enabled && (!clicked || !authorized)) {
        slot = -1;
        ++change;
    }
    if (!authorized) {
        inventoryOpen = false;
        return;
    }
    if ((opening || closing) && inventoryOpen != opening) {
        inventoryOpen = opening;
        ui.record({opening ? Stage::Opened : Stage::Closed});
    }
    if (!clicked) return;
    const void* callable = field<const void*>(factory, abi::ShulkerUi_functionCallableOffset);
    if (!callable) return; // Empty std::function has no physical slot.
    const uintptr_t table = field<uintptr_t>(callable, 0);
    if (table != targets.inventory && table != targets.hotbar) return;
    const int32_t index = *field<const int32_t*>(callable, abi::ShulkerUi_factoryCaptureOffset);
    const bool backpack = table == targets.inventory;
    const int32_t size = backpack ? backpackSize : hotbarSize;
    if (index < 0 || index >= size) return;
    const int32_t physicalSlot = backpack ? index + hotbarSize : index;
    ui.record({Stage::SlotClicked, physicalSlot});
    if (!enabled) return;
    slot = physicalSlot;
    world = revision;
    ++change;
}

}
