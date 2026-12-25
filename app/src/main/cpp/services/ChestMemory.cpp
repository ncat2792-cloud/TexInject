#include "ChestMemory.h"
#include "infinite_rust_wire.h"
#include "platform/net/InventoryWire.h"
#include <algorithm>
#include <utility>

namespace infinite {
namespace {
using net::InventoryWire;
using net::SlotMetadata;
constexpr size_t maxInventoryBytes = 10 * 1024 * 1024;
constexpr size_t queueLimit = 256;
constexpr size_t singleSlots = 27, doubleSlots = 54;
constexpr uint8_t ordinary = 0, chestContainer = 7;
constexpr size_t maxOpenBytes = 1024, maxCloseBytes = 16;
constexpr std::chrono::minutes lifetime(20);

Json unavailable(const char* reason) {
    Json result = object();
    cJSON_AddFalseToObject(result.get(), "ready");
    setString(result.get(), "error", reason);
    return result;
}
}

ChestMemory::Registry ChestMemory::itemRegistry(std::string_view body) {
    struct Guard {
        IrItemRegistry raw{};
        ~Guard() { ir_bedrock_item_registry_free(&raw); }
    } guard;
    IrError err{};
    if (!ir_bedrock_parse_item_registry(reinterpret_cast<const uint8_t*>(body.data()), body.size(),
                                        &guard.raw, &err))
        throw Error(err.code, err.message);
    Registry result;
    result.reserve(guard.raw.entries_len);
    for (size_t i = 0; i < guard.raw.entries_len; ++i) {
        const IrItemRegistryEntry& item = guard.raw.entries_ptr[i];
        std::string name(reinterpret_cast<const char*>(item.identifier.ptr), item.identifier.len);
        result.emplace(item.numeric_id, std::move(name));
    }
    return result;
}

bool ChestMemory::accepts(uint32_t packet) {
    return packet == registry || packet == open || packet == close || packet == content || packet == slot ||
        packet == disconnect || packet == startGame || packet == dimensionChange;
}

void ChestMemory::reset(bool clearItems) {
    world.clear();
    session = 0;
    window.reset();
    if (clearItems) {
        lastSave.clear();
        ++registryGeneration;
        items.clear();
    }
}

void ChestMemory::leave() {
    std::lock_guard lock(state);
    reset(true);
}

void ChestMemory::configure(bool enabled) {
    std::lock_guard lock(state);
    active = enabled;
    if (!enabled) {
        ++registryGeneration;
        pending.clear();
        problem.clear();
        window.reset();
    }
}

void ChestMemory::enter(uint64_t revision, const std::string& id, int dim) {
    std::lock_guard lock(state);
    if (session == revision && world == id && dimension == dim) return;
    if (!id.empty()) {
        const std::string save = id.substr(0, id.rfind('|'));
        if (!lastSave.empty() && lastSave != save) reset(true);
        lastSave = save;
    }
    window.reset();
    session = revision;
    world = id;
    dimension = dim;
}

void ChestMemory::receive(uint64_t revision, uint32_t packet, std::string_view body) {
    std::unique_lock lock(state);
    if (packet == disconnect || packet == startGame || packet == dimensionChange) {
        reset(packet != dimensionChange);
        return;
    }
    if (!enabled()) return;
    uint64_t generation = registryGeneration;
    try {
        if (packet == registry) {
            ++registryGeneration;
            generation = registryGeneration;
            lock.unlock();
            Registry parsed = itemRegistry(body);
            lock.lock();
            if (generation == registryGeneration) items.swap(parsed);
            lock.unlock();
            return;
        }
        if (revision == session && !world.empty()) observe(packet, body);
    } catch (const Error& error) {
        if (error.code != "inventory_wire") throw;
        if (packet == registry) {
            lock.lock();
            if (generation != registryGeneration) return;
            items.clear();
        }
        window.reset();
        problem = "箱子记忆数据格式错误，包类型 " + std::to_string(packet);
    }
}

void ChestMemory::observe(uint32_t packet, std::string_view body) {
    InventoryWire wire(body);
    if (packet == open) {
        window.reset();
        if (body.size() > maxOpenBytes) InventoryWire::invalid();
        const uint8_t id = wire.byte();
        const uint8_t type = wire.byte();
        if (type != ordinary || id == 0 || id == UINT8_MAX) return;
        const int32_t x = wire.signedNumber();
        const int32_t y = static_cast<int32_t>(wire.number());
        const int32_t z = wire.signedNumber();
        wire.varint(64); // Actor id ends the common prefix. Both games allow an extension.
        window = Window{id, Clock::now(), {world, dimension, x, y, z, {}}};
        return;
    }
    if (!window) return;
    if (packet == close) {
        const uint8_t id = wire.byte();
        const uint8_t type = wire.byte();
        if (body.size() > maxCloseBytes || wire.byte() > 1 || !wire.empty()) InventoryWire::invalid();
        if (id == window->id && type == ordinary) window.reset();
        return;
    }
    if (wire.number() != window->id || Clock::now() - window->opened >= lifetime) return;
    if (body.size() > maxInventoryBytes) InventoryWire::invalid();
    const uint32_t index = wire.number();
    std::vector<Stack>& slots = window->contents.slots;
    const auto stack = [this](const SlotMetadata& data) -> Stack {
        // Empty stacks have no registry entry.
        if (data.numericId == 0) return {};
        const auto entry = items.find(data.numericId);
        if (entry == items.end()) InventoryWire::invalid();
        return {entry->second, data.count, data.aux};
    };
    if (packet == content) {
        slots.clear();
        if (index != singleSlots && index != doubleSlots) return;
        slots.reserve(index);
        for (uint32_t i = 0; i < index; ++i) slots.push_back(stack(wire.item()));
        const InventoryWire::Container name = wire.container();
        if (!wire.empty()) InventoryWire::invalid();
        if (name.dynamic || (name.name != ordinary && name.name != chestContainer)) {
            slots.clear();
            return;
        }
    } else {
        if (index >= slots.size()) return;
        slots[index] = stack(wire.changedItem());
    }
    if (pending.size() == queueLimit) {
        pending.pop_front();
        problem = "箱子记忆待保存记录已满，最旧记录已移出";
    }
    pending.push_back(window->contents);
    ++sequence;
}

Json ChestMemory::serialize(const Snapshot& snapshot) {
    Json row = object();
    setString(row.get(), "worldId", snapshot.world);
    cJSON_AddNumberToObject(row.get(), "dimension", snapshot.dimension);
    cJSON_AddNumberToObject(row.get(), "x", snapshot.x);
    cJSON_AddNumberToObject(row.get(), "y", snapshot.y);
    cJSON_AddNumberToObject(row.get(), "z", snapshot.z);
    cJSON_AddNumberToObject(row.get(), "slotCount", snapshot.slots.size());
    cJSON* entries = cJSON_AddArrayToObject(row.get(), "items");
    for (size_t i = 0; i < snapshot.slots.size(); ++i) {
        const Stack& item = snapshot.slots[i];
        if (item.id.empty()) continue;
        Json stack = object();
        cJSON_AddNumberToObject(stack.get(), "slot", i);
        setString(stack.get(), "id", item.id);
        cJSON_AddNumberToObject(stack.get(), "count", item.count);
        cJSON_AddNumberToObject(stack.get(), "aux", item.aux);
        cJSON_AddItemToArray(entries, stack.release());
    }
    return row;
}

void ChestMemory::commit(bool requested) {
    std::lock_guard writer(storage);
    std::unique_lock lock(state);
    if (!problem.empty()) throw Error("chest_memory", std::exchange(problem, {}));
    if (pending.empty() || (writeFailed && !requested)) return;
    const uint64_t through = sequence;
    const std::deque<Snapshot> batch = pending;
    lock.unlock();
    Json command = object();
    setString(command.get(), "action", "save");
    cJSON* rows = cJSON_AddArrayToObject(command.get(), "rows");
    for (const Snapshot& row : batch) cJSON_AddItemToArray(rows, serialize(row).release());
    try {
        chestStorage(*command);
    } catch (const Error&) {
        writeFailed = true;
        throw;
    }
    writeFailed = false;
    lock.lock();
    const size_t arrivals = sequence - through;
    while (pending.size() > arrivals) pending.pop_front();
}

Json ChestMemory::toggle() {
    std::lock_guard writer(storage);
    const bool next = !enabled();
    Json command = object();
    setString(command.get(), "action", "setEnabled");
    cJSON_AddBoolToObject(command.get(), "enabled", next);
    chestStorage(*command);
    configure(next);
    writeFailed = false;
    return command;
}

Json ChestMemory::search(const std::string& id, const std::string& query, int offset, int limit) {
    Json command = object();
    setString(command.get(), "action", "search");
    setString(command.get(), "worldId", id);
    setString(command.get(), "query", query);
    cJSON_AddNumberToObject(command.get(), "offset", offset);
    cJSON_AddNumberToObject(command.get(), "limit", limit);
    return chestStorage(*command);
}

Json ChestMemory::page(uint64_t revision, const cJSON& arguments) {
    std::string id;
    {
        std::lock_guard lock(state);
        if (!enabled()) return unavailable("chest_memory_disabled");
        if (session != revision || world.empty()) return unavailable("world_unavailable");
        id = world;
    }
    Json rows = search(id, cJSON_GetArrayItem(&arguments, 1)->valuestring,
        cJSON_GetArrayItem(&arguments, 2)->valueint, cJSON_GetArrayItem(&arguments, 3)->valueint);
    std::lock_guard lock(state);
    if (session != revision || world != id) return unavailable("world_changed");
    if (!enabled()) return unavailable("chest_memory_disabled");
    return rows;
}

}
