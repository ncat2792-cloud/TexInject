#include "AutoFishingFeature.h"

#include "HookManager.h"
#include "platform/net/InventoryWire.h"
#include "Startup.h"
#include "generated/Layout.h"
#include <algorithm>
#include <cassert>
#include <dobby.h>
#include <vector>

namespace infinite::game {
namespace {
using Clock = FishingCycle::Clock;
using net::InventoryWire;
using net::SlotMetadata;
using namespace std::chrono_literals;
constexpr std::string_view fishingRod = "minecraft:fishing_rod";
constexpr uint32_t playerInventory = 0;
constexpr size_t maximumPacketBytes = 4 * 1024 * 1024;
constexpr uint32_t actorEventMask = 0xff;
AutoFishingFeature* observer = nullptr;

void observeBite(void*, DobbyRegisterContext* registers) {
    const uint32_t event = static_cast<uint32_t>(registers->general.regs.x1) & actorEventMask;
    observer->bite(reinterpret_cast<const void*>(registers->general.regs.x0), event);
}

FishingStatistics::Stack stack(SlotMetadata slot) {
    return {{slot.numericId, static_cast<uint16_t>(slot.aux)}, slot.count};
}

std::optional<bool> heldRod(const InventoryReader& reader, void* player) {
    try {
        return reader.selectedItemIs(player, fishingRod);
    } catch (const Error& error) {
        if (error.code != "inventory_unavailable") throw;
        return std::nullopt;
    }
}
}

uintptr_t AutoFishingFeature::resolve(Signatures& signatures) {
    const uintptr_t table = signatures.resolve("FishingHook_fishingAddressPoint");
    const uintptr_t event = signatures.resolve("FishingHook_handleEntityEventWitness");
    if (signatures.image().pointer(table + abi::FishingHook_fishingEventVirtualSlot * sizeof(uintptr_t)) != event)
        throw Error("game_signature", "鱼漂实体事件入口发生变化");
    return event;
}

void AutoFishingFeature::install(Signatures& signatures, HookManager& hooks) {
    if (installed.load(std::memory_order_acquire)) return;
    const uintptr_t target = resolve(signatures);
    fishingTable = signatures.resolve("FishingHook_fishingAddressPoint");
    observer = this;
    hooks.instrument(target, reinterpret_cast<void*>(observeBite));
    installed.store(true, std::memory_order_release);
}

AutoFishingFeature::Hook AutoFishingFeature::identify(const void* actor) {
    return {reinterpret_cast<uintptr_t>(actor), field<uintptr_t>(actor, abi::Actor_registryOffset),
        field<uint32_t>(actor, abi::Actor_entityOffset)};
}

void AutoFishingFeature::bite(const void* actor, uint32_t event) {
    if (event != abi::AutoFishing_biteEventId) return;
    if (field<uintptr_t>(actor, 0) != fishingTable) return;
    const Hook hook = identify(actor);
    if (onBite) onBite(hook.entity);
    if (!enabled.load(std::memory_order_acquire)) return;
    const uint64_t epoch = generation.load(std::memory_order_acquire);
    std::lock_guard lock(mutex);
    if (!enabled.load(std::memory_order_relaxed) || epoch != generation.load(std::memory_order_relaxed)) return;
    bites[nextBite++ % bites.size()] = {hook, Clock::now(), epoch};
}

bool AutoFishingFeature::takeBite(Hook hook, Time now, uint64_t epoch) {
    bool seen = false;
    for (Bite& bite : bites) {
        if (bite.generation != epoch || now < bite.when || now - bite.when > 1s) continue;
        if (bite.hook == hook) {
            bite = {};
            seen = true;
        }
    }
    return seen;
}

bool AutoFishingFeature::ready(const Startup& startup) {
    return startup.autoFishing.installed.load(std::memory_order_acquire) && startup.worlds.identityReady() &&
        startup.inventoryReader.ready() && startup.playerObservation.ready(PlayerObservation::Kind::FishingFloat) &&
        startup.playerObservation.ready(PlayerObservation::Kind::Hud) &&
        startup.playerActionPort.ready(PlayerActions::Kind::Use);
}

void AutoFishingFeature::setEnabled(Startup& startup, std::optional<bool> requested) {
    std::lock_guard lock(mutex);
    const bool previous = enabled.load(std::memory_order_relaxed);
    bool enable = !previous;
    if (requested) enable = *requested;
    if (enable == previous) return;
    if (!enable) {
        stop(StopReason::Manual);
        return;
    }
    if (!ready(startup)) throw Error("auto_fishing_unavailable", "自动钓鱼入口不可用");
    const uint64_t revision = startup.worlds.revision();
    if (world != revision) itemNames.clear();
    world = revision;
    if (serverWorld != world) {
        serverWorld = world;
        serverInventory.reset();
    }
    namesChanged = false;
    currentIdentity = false;
    statistics.start(world, serverInventory);
    const Time now = Clock::now();
    cycle.reset(now, 250ms);
    nextSample = now;
    nextInventorySample = now;
    rodLost.reset();
    generation.fetch_add(1, std::memory_order_release);
    enabled.store(true, std::memory_order_release);
}

void AutoFishingFeature::stop(StopReason reason) {
    enabled.store(false, std::memory_order_release);
    generation.fetch_add(1, std::memory_order_release);
    if (action) {
        finishAction(Clock::now());
        if (action) action->ticket->cancel();
        action.reset();
    }
    statistics.stop(reason);
}

void AutoFishingFeature::reset(FeatureReset reason) {
    std::lock_guard lock(mutex);
    if (!enabled.load(std::memory_order_relaxed)) return;
    if (reason != FeatureReset::Pause) {
        stop(StopReason::WorldChanged);
        return;
    }
    generation.fetch_add(1, std::memory_order_release);
    if (action) action->ticket->cancel();
    bites = {};
}

void AutoFishingFeature::finishAction(Time now) {
    const PlayerActions::State state = action->ticket->status().state;
    if (!PlayerActions::terminal(state)) return;
    if (state == PlayerActions::State::Submitted || state == PlayerActions::State::Uncertain) {
        cycle.commit(action->action, now, action->uid);
        if (action->action == Action::Reel && state == PlayerActions::State::Submitted) statistics.reeled();
    } else {
        cycle.reset(now, 500ms);
    }
    action.reset();
}

void AutoFishingFeature::tick(Startup& startup, void* game) {
    if (!enabled.load(std::memory_order_acquire)) return;
    if (!startup.authentication.authorized()) {
        reset(FeatureReset::Session);
        return;
    }
    if (!startup.visibleWorld) return;
    const Time now = Clock::now();
    const uint64_t revision = startup.worlds.revision();
    const uint64_t epoch = generation.load(std::memory_order_acquire);
    void* client = startup.clients.primary(game);
    if (!client || !startup.playerObservation.controlAllowed(client)) return;
    void* player = startup.clients.player(client);
    if (!player) return;

    std::lock_guard lock(mutex);
    if (!enabled.load(std::memory_order_relaxed) || epoch != generation.load(std::memory_order_relaxed) ||
        revision != world || now < nextSample) return;
    nextSample = now + 50ms;
    if (!currentIdentity) {
        try {
            currentIdentity = startup.worlds.snapshot(game).has_value();
        } catch (const Error& error) {
            if (error.code != "game_world_changed") throw;
            return;
        }
        if (!currentIdentity) return;
    }
    if ((!serverInventory || namesChanged) && now >= nextInventorySample) {
        nextInventorySample = now + 250ms;
        sampleInventory(startup.inventoryReader, player);
    }
    if (action) {
        finishAction(now);
        if (action) return;
    }
    const std::optional<bool> rod = heldRod(startup.inventoryReader, player);
    if (!rod) return;
    if (!*rod) {
        cycle.reset(now, 250ms);
        if (!rodLost) rodLost = now;
        if (now - *rodLost >= 1500ms) stop(StopReason::RodLost);
        return;
    }
    rodLost.reset();
    const std::optional<PlayerObservation::FishingFloat> current = startup.playerObservation.fishingFloat(player);
    if (!current) return;
    std::optional<Hook> hook;
    if (current->actor) hook = identify(current->actor);
    const bool bite = hook && takeBite(*hook, now, epoch);
    const Action intent = cycle.observe(now, current->uid, bite);
    if (intent == Action::None) return;

    const int64_t uid = current->uid;
    PlayerActions::Request request{.world = revision, .kind = PlayerActions::Kind::Use};
    request.permit = [this, &startup, revision, epoch, uid, hook](void* livePlayer, void*) {
        if (heldRod(startup.inventoryReader, livePlayer) != true) return false;
        const std::optional<PlayerObservation::FishingFloat> live = startup.playerObservation.fishingFloat(livePlayer);
        if (!live || live->uid != uid) return false;
        if (hook && (!live->actor || *hook != identify(live->actor))) return false;
        return generation.load(std::memory_order_acquire) == epoch && startup.worlds.revision() == revision;
    };
    action = Pending{startup.playerActions.submit(std::move(request)), intent, uid};
}

bool AutoFishingFeature::accepts(uint32_t packet) const {
    return installed.load(std::memory_order_acquire) && (packet == ChestMemory::content || packet == ChestMemory::slot);
}

void AutoFishingFeature::receive(uint64_t revision, uint32_t packet, std::string_view body) {
    assert(packet == ChestMemory::content || packet == ChestMemory::slot);
    std::lock_guard lock(mutex);
    if (revision < serverWorld) return;
    if (revision != serverWorld) {
        serverWorld = revision;
        serverInventory.reset();
    }
    try {
        InventoryWire wire(body);
        if (wire.number() != playerInventory) return;
        if (body.size() >= maximumPacketBytes) InventoryWire::invalid();
        const uint32_t index = wire.number();
        if (packet == ChestMemory::content) {
            if (index != FishingStatistics::slots) InventoryWire::invalid();
            FishingStatistics::Inventory fresh{};
            for (FishingStatistics::Stack& item : fresh) item = stack(wire.item());
            wire.container();
            if (!wire.empty()) InventoryWire::invalid();
            serverInventory = fresh;
            statistics.replace(revision, fresh);
            if (revision == world) namesChanged = true;
            return;
        }
        if (index >= FishingStatistics::slots) InventoryWire::invalid();
        const FishingStatistics::Stack changed = stack(wire.changedItem());
        if (serverInventory) (*serverInventory)[index] = changed;
        statistics.update(revision, index, changed);
        if (revision == world) namesChanged = true;
    } catch (const Error& error) {
        if (error.code != "inventory_wire") throw;
        serverInventory.reset();
        statistics.observationLost(revision);
    }
}

void AutoFishingFeature::sampleInventory(const InventoryReader& reader, void* player) {
    namesChanged = false;
    const bool missing = std::ranges::any_of(statistics.gained, [this](const std::pair<const FishingStatistics::Item, uint64_t>& gain) {
        return !itemNames.contains(gain.first.runtimeId);
    });
    if (serverInventory && !missing) return;
    try {
        const Json inventory = reader.capture(player);
        const cJSON* items = cJSON_GetObjectItemCaseSensitive(inventory.get(), "items");
        assert(items);
        FishingStatistics::Inventory baseline{};
        for (const cJSON* item = items->child; item; item = item->next) {
            const size_t index = static_cast<size_t>(integerField(item, "slot"));
            assert(index < FishingStatistics::slots);
            const int32_t numericId = static_cast<int32_t>(integerField(item, "numericId"));
            const uint16_t aux = static_cast<uint16_t>(integerField(item, "aux"));
            const uint32_t count = static_cast<uint32_t>(integerField(item, "count"));
            itemNames.insert_or_assign(numericId, stringField(item, "id"));
            baseline[index] = {{numericId, aux}, count};
        }
        if (!serverInventory) {
            serverInventory = baseline;
            statistics.replace(world, baseline);
        }
    } catch (const Error& error) {
        if (error.code != "inventory_unavailable" && error.code != "inventory_wire") throw;
    }
}

Json AutoFishingFeature::status(bool available) const {
    std::lock_guard lock(mutex);
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", available);
    writeStatistics(*result);
    return result;
}

void AutoFishingFeature::writeStatistics(cJSON& result) const {
    const bool running = enabled.load(std::memory_order_relaxed);
    cJSON_AddNumberToObject(&result, "schemaVersion", 1);
    cJSON_AddNumberToObject(&result, "session", statistics.session);
    cJSON_AddBoolToObject(&result, "enabled", running);
    cJSON_AddBoolToObject(&result, "tracking", running);
    cJSON_AddBoolToObject(&result, "inventoryReady", statistics.inventoryReady);
    cJSON_AddNumberToObject(&result, "reels", statistics.reels);
    cJSON_AddNumberToObject(&result, "reason", static_cast<int>(statistics.reason));
    cJSON_AddBoolToObject(&result, "truncated", statistics.truncated);
    cJSON* items = cJSON_AddArrayToObject(&result, "items");
    std::vector<std::pair<FishingStatistics::Item, uint64_t>> gains(statistics.gained.begin(), statistics.gained.end());
    std::stable_sort(gains.begin(), gains.end(), [](const std::pair<FishingStatistics::Item, uint64_t>& lhs,
        const std::pair<FishingStatistics::Item, uint64_t>& rhs) { return lhs.second > rhs.second; });
    for (const std::pair<FishingStatistics::Item, uint64_t>& gain : gains) {
        cJSON* row = cJSON_CreateObject();
        const std::map<int32_t, std::string>::const_iterator name = itemNames.find(gain.first.runtimeId);
        if (name == itemNames.end()) setString(row, "name", "");
        else setString(row, "name", name->second);
        cJSON_AddNumberToObject(row, "runtimeId", gain.first.runtimeId);
        cJSON_AddNumberToObject(row, "aux", gain.first.aux);
        cJSON_AddNumberToObject(row, "count", gain.second);
        cJSON_AddItemToArray(items, row);
    }
}

Json AutoFishingFeature::notifications() {
    std::lock_guard lock(mutex);
    Json result = object();
    switch (statistics.takeNotice()) {
    case FishingStatistics::Notice::None:
        setString(result.get(), "notice", "none");
        break;
    case FishingStatistics::Notice::Summary:
        setString(result.get(), "notice", "summary");
        writeStatistics(*result);
        break;
    case FishingStatistics::Notice::Reel:
        setString(result.get(), "notice", "reel");
        cJSON_AddNumberToObject(result.get(), "reels", statistics.reels);
        break;
    }
    return result;
}

Feature AutoFishingFeature::descriptor() {
    const auto query = [](const FeatureCall& call) { return call.game.autoFishing.status(ready(call.game)); };
    Feature feature{"autoFishing", "自动钓鱼", "自动化",
        {{"status", ControlAccess::Authorized, query}, {"statistics", ControlAccess::Authorized, query}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
              AutoFishingFeature& fishing = call.game.autoFishing;
              fishing.setEnabled(call.game, std::nullopt);
              return fishing.status(ready(call.game));
          }},
         {"enable", ControlAccess::Authorized, [](const FeatureCall& call) {
              call.game.autoFishing.setEnabled(call.game, true);
              return call.game.autoFishing.status(ready(call.game));
          }},
         {"takeNotifications", ControlAccess::Authorized, [](const FeatureCall& call) {
              return call.game.autoFishing.notifications();
          }}}};
    feature.reset = [](Startup& game, FeatureReset reason) { game.autoFishing.reset(reason); };
    feature.tick = [](Startup& game, void* client) { game.autoFishing.tick(game, client); };
    return feature;
}

}
