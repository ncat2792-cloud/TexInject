#include "AutoFarmerFeature.h"
#include "Startup.h"
#include "generated/Layout.h"
#include <cassert>

namespace infinite::game {
namespace {
using Transactions = InventoryTransactions;
constexpr Transactions::Owner owner = Transactions::Owner::AutoFarmer;
constexpr std::chrono::milliseconds manualPause{1500}, cropWait{1800}, seedRead{200};
constexpr std::chrono::milliseconds plantRetry{150}, seedWait{2500};
constexpr unsigned maximumPlantAttempts = 4;
constexpr std::chrono::seconds operationLimit{30}, queueLimit{2}, deferredWait{5};
}

bool AutoFarmerFeature::ready(const Startup& startup) {
    return startup.updateError.empty() && startup.clients.ready() && startup.worlds.ready() &&
        startup.inventoryReader.miningReady() && startup.inventoryReader.inspectionReady() &&
        startup.inventoryPort.native.ready() && startup.hotbarSelection.ready() && startup.nativeBlockUse.ready() &&
        startup.playerActionPort.ready(PlayerActions::Kind::Mine) && startup.playerActionPort.ready(PlayerActions::Kind::Place) &&
        startup.miningObservation.ready() && startup.playerObservation.ready(PlayerObservation::Kind::Hud) &&
        startup.playerEnvironment.ready(PlayerEnvironment::Kind::Blocks) &&
        startup.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial);
}

AutoFarmerFeature::Actor AutoFarmerFeature::actor(const Startup& startup, void* player) {
    const MiningObservation::Sample mining = startup.miningObservation.sample(startup.worlds.revision(), player);
    return {field<uintptr_t>(player, abi::Actor_registryOffset), mining.mode,
        field<uint32_t>(player, abi::Actor_entityOffset)};
}

Json AutoFarmerFeature::status(bool available) const {
    std::lock_guard lock(mutex);
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", available);
    cJSON_AddBoolToObject(result.get(), "enabled", enabled);
    cJSON_AddBoolToObject(result.get(), "working", active.has_value());
    setString(result.get(), "error", error);
    if (active) {
        cJSON_AddNumberToObject(result.get(), "x", active->target.x);
        cJSON_AddNumberToObject(result.get(), "y", active->target.y);
        cJSON_AddNumberToObject(result.get(), "z", active->target.z);
        setString(result.get(), "crop", std::string(farming::identifier(active->crop)));
    }
    return result;
}

void AutoFarmerFeature::toggle(Startup& startup) {
    std::lock_guard lock(mutex);
    if (!enabled && !ready(startup)) throw Error("feature_unavailable", "自动农民工需要原生采掘、种植和库存服务");
    enabled = !enabled;
    if (!enabled) {
        cancel(startup);
        if (active) active->phase = Phase::Restore;
    }
    pausedUntil = {};
    error.clear();
}

void AutoFarmerFeature::cancel(Startup& startup) {
    if (action) action->cancel();
    if (!pending) return;
    startup.inventoryTransactions.cancel(pending->ticket);
    if (pending->selected) startup.inventoryTransactions.interruptSelection(pending->ticket);
}

void AutoFarmerFeature::finish(Startup& startup) {
    cancel(startup);
    startup.inventoryTransactions.release(owner);
    active.reset();
    pausedUntil = Transactions::Clock::now() + std::chrono::milliseconds(50);
}

void AutoFarmerFeature::restore(std::string reason, bool defer) {
    assert(active);
    error = std::move(reason);
    active->phase = Phase::Restore;
    if (!defer) return;
    deferred[nextDeferred] = Deferred{active->target, Transactions::Clock::now() + deferredWait};
    nextDeferred = (nextDeferred + 1) % deferred.size();
}

void AutoFarmerFeature::reset(Startup& startup, FeatureReset reason) {
    std::lock_guard lock(mutex);
    cancel(startup);
    scan.reset();
    scanPending.reset();
    if (reason == FeatureReset::Session) enabled = false;
    if (reason == FeatureReset::Pause) {
        if (active) active->phase = Phase::Restore;
        return;
    }
    finish(startup);
    deferred = {};
}

bool AutoFarmerFeature::begin(Startup& startup, void* player, Transactions::Session scope,
    Position target, farming::Crop crop, uint8_t face) {
    assert(!active && !pending && !action);
    const farming::Inventory inventory = startup.inventoryReader.automationInventory(player, InventoryReader::AutomationFields::Farming);
    const Actor identity = actor(startup, player);
    if (!identity.mode || !startup.inventoryTransactions.acquire(scope, owner)) return false;
    active = Run{scope, identity, ++serial, startup.hotbarSelection.userSequence(), target, crop, face,
        inventory.selected, inventory.selected, inventory.slots[inventory.selected], {}, Phase::Tool,
        Transactions::Clock::now()};
    error.clear();
    return true;
}

bool AutoFarmerFeature::enqueue(Startup& startup, const Transactions::Operation& operation,
    std::optional<uint8_t> selected, Phase next) {
    assert(active && !pending);
    const Transactions::EnqueueResult result = startup.inventoryTransactions.enqueue(active->scope, owner, operation,
        Transactions::Clock::now() + queueLimit);
    if (result.admission == Transactions::Admission::Invalid)
        throw Error("farming_contract", "自动农民工生成了无效库存事务");
    if (result.admission != Transactions::Admission::Queued) {
        if (next == Phase::Restore) {
            error = "inventory_restore_unavailable";
            finish(startup);
            return false;
        }
        restore("inventory_request_unavailable", true);
        return false;
    }
    pending = Pending{*result.ticket, active->id, selected, next};
    return true;
}

void AutoFarmerFeature::prepareItem(Startup& startup, const farming::Inventory& inventory, uint16_t source, Phase next) {
    assert(active);
    active->expected = inventory.slots[source];
    if (source < Transactions::Position::hotbarSlots) {
        if (source == inventory.selected) active->phase = next;
        else enqueue(startup, Transactions::Select{static_cast<uint8_t>(source), active->userSequence},
            static_cast<uint8_t>(source), next);
        return;
    }
    const uint16_t destination = farming::workingSlot(inventory, active->original);
    const farming::Item& from = inventory.slots[source];
    const farming::Item& to = inventory.slots[destination];
    if (from.networkId <= 0 || (!to.identifier.empty() && to.networkId <= 0)) {
        restore("inventory_identity_unavailable", true);
        return;
    }
    Transactions::Transfer::Kind kind = Transactions::Transfer::Kind::WholeMove;
    uint16_t count = from.count;
    if (!to.identifier.empty()) {
        kind = Transactions::Transfer::Kind::Swap;
        count = 0;
    }
    const Transactions::Transfer transfer{kind, {{0, source}, from.networkId, from.count},
        {{0, destination}, to.networkId, to.count}, count};
    enqueue(startup, transfer, {}, active->phase);
}

void AutoFarmerFeature::choose(Startup& startup, const farming::Inventory& inventory, bool planting) {
    assert(active);
    std::optional<uint16_t> source;
    if (planting) source = farming::seedSlot(inventory, active->crop);
    else source = farming::fortuneTool(inventory);
    if (source) {
        prepareItem(startup, inventory, *source, planting ? Phase::Plant : Phase::Harvest);
        return;
    }
    if (planting) {
        if (Transactions::Clock::now() >= active->deadline) restore("no_seed", true);
        return;
    }
    active->expected = inventory.slots[inventory.selected];
    active->phase = Phase::Harvest;
}

void AutoFarmerFeature::submit(Startup& startup, bool planting) {
    assert(active && !action);
    const Run& run = *active;
    PlayerActions::Request request{run.scope.world, PlayerActions::Kind::Mine};
    Position target = run.target;
    if (planting) {
        --target.y;
        request.kind = PlayerActions::Kind::Place;
        request.held = PlayerActions::Request::HeldStack{run.selected, run.expected.networkId};
        request.click = {0.5f, 0.9375f, 0.5f};
        if (active->plantAttempts == 0) active->deadline = Transactions::Clock::now() + cropWait;
        ++active->plantAttempts;
    }
    request.block = PlayerActions::Block{target.x, target.y, target.z, planting ? uint8_t{1} : run.face};
    request.targeting = PlayerActions::Targeting::ExplicitBlock;
    request.permit = [this, &startup, id = run.id, planting](void* player, void* client) {
        return permit(startup, player, client, id, planting);
    };
    action = startup.playerActions.submit(std::move(request));
}

void AutoFarmerFeature::collect(Startup& startup) {
    if (pending) {
        const std::optional<Transactions::Result> result = startup.inventoryTransactions.takeResult(pending->ticket);
        if (!result) return;
        const Pending completed = *pending;
        pending.reset();
        if (!active || active->id != completed.run) return;
        if (result->state == Transactions::State::Confirmed) {
            if (completed.selected) active->selected = *completed.selected;
            if (completed.next == Phase::Restore) finish(startup);
            else if (active->phase != Phase::Restore) active->phase = completed.next;
        } else if (completed.next == Phase::Restore) finish(startup);
        else {
            active->alternativeSelection = completed.selected;
            restore("inventory_outcome_unconfirmed", true);
        }
    }
    if (!action) return;
    const PlayerActions::Result result = action->status();
    if (!PlayerActions::terminal(result.state)) return;
    action.reset();
    if (!active || active->phase == Phase::Restore) return;
    const bool planting = active->phase == Phase::Plant;
    const Time now = Transactions::Clock::now();
    if (result.state == PlayerActions::State::Submitted || result.state == PlayerActions::State::Uncertain) {
        active->phase = planting ? Phase::WaitPlant : Phase::WaitHarvest;
        active->deadline = now + cropWait;
        return;
    }
    assert(result.reason != nullptr);
    if (planting && result.state == PlayerActions::State::Rejected && active->plantAttempts < maximumPlantAttempts &&
        (std::string_view(result.reason) == "player_action_sender_unavailable" ||
            std::string_view(result.reason) == "player_action_busy")) {
        active->nextPlant = now + plantRetry;
        return;
    }
    restore(result.reason, true);
}

void AutoFarmerFeature::restoreSlot(Startup& startup, void* player) {
    assert(active);
    const farming::Inventory inventory = startup.inventoryReader.automationInventory(player, InventoryReader::AutomationFields::Farming);
    if (inventory.selected == active->original ||
        !farming::sameItem(inventory.slots[active->original], active->originalItem, false)) {
        finish(startup);
        return;
    }
    enqueue(startup, Transactions::Select{active->original, active->userSequence}, active->original, Phase::Restore);
}

void AutoFarmerFeature::tick(Startup& startup, void* game) {
    std::lock_guard lock(mutex);
    collect(startup);
    if (!enabled && !active) return;
    if (!startup.visibleWorld || !startup.authentication.authorized()) {
        cancel(startup);
        if (active) active->phase = Phase::Restore;
        return;
    }
    const uint64_t revision = startup.worlds.revision();
    const std::optional<uint64_t> connection = startup.worlds.connectionGeneration(revision);
    if (!connection) return;
    void* client = startup.clients.primary(game);
    void* player = nullptr;
    if (client && startup.playerObservation.controlAllowed(client)) player = startup.clients.player(client);
    if (!player) return;
    try { update(startup, client, player, {revision, *connection}); }
    catch (const Error& failure) {
        if (failure.code != "inventory_unavailable" && failure.code != "inventory_wire" && failure.code != "player_position_unavailable") throw;
        error = failure.code;
        cancel(startup);
        if (active) restore(failure.code, true);
    }
}

void AutoFarmerFeature::update(Startup& startup, void* client, void* player, Transactions::Session scope) {
    const Time now = Transactions::Clock::now();
    if (startup.inventoryPort.manualWindowOpen(scope.world)) {
        finish(startup);
        pausedUntil = now + manualPause;
        return;
    }
    if (active && (active->scope != scope || active->actor != actor(startup, player) ||
        active->userSequence != startup.hotbarSelection.userSequence())) {
        finish(startup);
        pausedUntil = now + manualPause;
    }
    if (pending || action) return;
    if (!active) {
        if (!enabled || now < pausedUntil) return;
        const std::optional<std::pair<Position, farming::Crop>> candidate = find(startup, player, client);
        if (candidate) begin(startup, player, scope, candidate->first, candidate->second, 1);
        return;
    }
    const uint8_t selected = startup.inventoryReader.selectedHotbar(player);
    if (active->alternativeSelection == selected) active->selected = selected;
    active->alternativeSelection.reset();
    if (selected != active->selected) {
        finish(startup);
        pausedUntil = now + manualPause;
        return;
    }
    if (active->phase != Phase::Restore && now - active->started > operationLimit) restore("farming_timeout", true);
    if (active->phase == Phase::Restore) {
        restoreSlot(startup, player);
        return;
    }
    const Surface observed = surface(startup, player, client, active->target, active->crop);
    switch (active->phase) {
    case Phase::Tool:
        if (observed != Surface::Mature) {
            restore("harvest_target_changed", true);
            return;
        }
        choose(startup, startup.inventoryReader.automationInventory(player, InventoryReader::AutomationFields::Farming), false);
        return;
    case Phase::Harvest: submit(startup, false); return;
    case Phase::WaitHarvest:
        if (observed == Surface::Empty) {
            publish(false);
            active->phase = Phase::Seed;
            active->deadline = now + seedWait;
        } else if (observed != Surface::Mature || now >= active->deadline) restore("harvest_not_confirmed", true);
        return;
    case Phase::Seed:
        if (observed != Surface::Empty) {
            restore("plant_position_occupied", true);
            return;
        }
        if (now < active->nextSeed) return;
        active->nextSeed = now + seedRead;
        choose(startup, startup.inventoryReader.automationInventory(player, InventoryReader::AutomationFields::Farming), true);
        return;
    case Phase::Plant:
        if (active->plantAttempts && now >= active->deadline) {
            restore("plant_not_sent", true);
            return;
        }
        if (now >= active->nextPlant) submit(startup, true);
        return;
    case Phase::WaitPlant:
        if (observed == Surface::Planted) {
            publish(true);
            restore({}, false);
        } else if (observed != Surface::Empty || now >= active->deadline) restore("plant_not_confirmed", true);
        return;
    case Phase::Restore: break;
    }
    assert(false);
}

void AutoFarmerFeature::publish(bool replanted) {
    assert(active);
    Json event = object();
    setString(event.get(), "stage", replanted ? "replanted" : "cleared");
    setString(event.get(), "crop", std::string(farming::identifier(active->crop)));
    cJSON_AddNumberToObject(event.get(), "x", active->target.x);
    cJSON_AddNumberToObject(event.get(), "y", active->target.y);
    cJSON_AddNumberToObject(event.get(), "z", active->target.z);
    history.record(active->scope.world, std::move(event));
}

Json AutoFarmerFeature::events(uint64_t world, std::string_view expectedWorld, std::string_view cursor) {
    return history.read(world, expectedWorld, cursor);
}

Feature AutoFarmerFeature::descriptor() {
    Feature feature{"autoFarmer", "自动农民工", "自动化",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
              return call.game.autoFarmer.status(ready(call.game));
          }}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
              call.game.autoFarmer.toggle(call.game);
              return call.game.autoFarmer.status(ready(call.game));
          }}}};
    feature.reset = [](Startup& startup, FeatureReset reason) { startup.autoFarmer.reset(startup, reason); };
    feature.tick = [](Startup& startup, void* game) { startup.autoFarmer.tick(startup, game); };
    feature.scriptToggle = "toggleAutoFarmer";
    feature.eventType = "farming";
    feature.events = [](Startup& startup, const cJSON& arguments) {
        if (!ready(startup)) throw Error("event_observer_unavailable", "event_observer_unavailable");
        return startup.autoFarmer.events(startup.worlds.revision(), cJSON_GetArrayItem(&arguments, 2)->valuestring,
            cJSON_GetArrayItem(&arguments, 3)->valuestring);
    };
    return feature;
}

}
