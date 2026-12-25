#include "AutoBreedFeature.h"
#include "Startup.h"
#include "generated/Layout.h"
#include <cassert>

namespace infinite::game {
namespace {
using Transactions = InventoryTransactions;
constexpr Transactions::Owner owner = Transactions::Owner::AutoBreed;
constexpr std::chrono::milliseconds samplePeriod{150}, feedWait{1800}, manualPause{1500}, attackPeriod{500};
constexpr std::chrono::milliseconds idlePeriod{600}, suspensionThreshold{250};
constexpr std::chrono::seconds queueLimit{2}, operationLimit{16};
}

bool AutoBreedFeature::ready(const Startup& startup) {
    return startup.updateError.empty() && startup.clients.ready() && startup.worlds.ready() &&
        startup.playerEnvironment.breedingReady() && startup.inventoryReader.ready() &&
        startup.inventoryReader.inspectionReady() && startup.inventoryPort.native.ready() &&
        startup.hotbarSelection.ready() && startup.playerObservation.ready(PlayerObservation::Kind::Hud) &&
        startup.playerActionPort.ready(PlayerActions::Kind::Interact);
}

AutoBreedFeature::Actor AutoBreedFeature::actor(const Startup& startup, void* player) {
    const std::optional<PlayerActionPort::Mode> mode = startup.playerActionPort.mode(player);
    uintptr_t token = 0;
    if (mode) token = reinterpret_cast<uintptr_t>(mode->value);
    return {field<uintptr_t>(player, abi::Actor_registryOffset), token, field<uint32_t>(player, abi::Actor_entityOffset)};
}

Json AutoBreedFeature::status(bool available, bool prankAvailable) const {
    std::lock_guard lock(mutex);
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", available);
    cJSON_AddBoolToObject(result.get(), "enabled", enabled);
    cJSON_AddBoolToObject(result.get(), "working", active.has_value());
    cJSON_AddBoolToObject(result.get(), "prank", active && active->prank);
    cJSON_AddBoolToObject(result.get(), "prankReady", prankAvailable);
    setString(result.get(), "error", error);
    return result;
}

void AutoBreedFeature::toggle(Startup& startup) {
    std::lock_guard lock(mutex);
    if (!enabled && !ready(startup)) throw Error("feature_unavailable", "自动交配需要实体交互和库存服务");
    enabled = !enabled;
    if (!enabled) {
        cancel(startup);
        if (active) active->phase = Phase::Restore;
    }
    pausedUntil = Transactions::Clock::now() + samplePeriod;
    error.clear();
}

void AutoBreedFeature::cancel(Startup& startup) {
    if (action) action->cancel();
    if (!pending) return;
    startup.inventoryTransactions.cancel(pending->ticket);
    if (pending->selected) startup.inventoryTransactions.interruptSelection(pending->ticket);
}

void AutoBreedFeature::finish(Startup& startup) {
    cancel(startup);
    startup.inventoryTransactions.release(owner);
    active.reset();
}

void AutoBreedFeature::restore(std::string reason) {
    assert(active);
    active->phase = Phase::Restore;
    error = std::move(reason);
}

void AutoBreedFeature::reset(Startup& startup, FeatureReset reason) {
    std::lock_guard lock(mutex);
    cancel(startup);
    animals.clear();
    nextSample = {};
    nextScan = {};
    lastUpdate = {};
    if (reason == FeatureReset::Session) enabled = false;
    if (reason == FeatureReset::Pause) {
        if (active) active->phase = Phase::Restore;
        return;
    }
    finish(startup);
    attempts.reset();
}

bool AutoBreedFeature::enqueue(Startup& startup, const Transactions::Operation& operation,
    std::optional<uint8_t> selected, bool restoring) {
    assert(active && !pending);
    const Transactions::EnqueueResult result = startup.inventoryTransactions.enqueue(active->scope, owner, operation,
        Transactions::Clock::now() + queueLimit);
    if (result.admission == Transactions::Admission::Invalid) throw Error("breeding_contract", "自动交配生成了无效库存事务");
    if (result.admission != Transactions::Admission::Queued) {
        if (restoring) {
            error = "inventory_restore_unavailable";
            finish(startup);
        }
        else restore("inventory_request_unavailable");
        return false;
    }
    pending = Pending{*result.ticket, active->id, selected, restoring};
    return true;
}

void AutoBreedFeature::collect(Startup& startup) {
    if (pending) {
        const std::optional<Transactions::Result> result = startup.inventoryTransactions.takeResult(pending->ticket);
        if (!result) return;
        const Pending completed = *pending;
        pending.reset();
        if (!active || active->id != completed.run) return;
        if (result->state == Transactions::State::Confirmed) {
            if (completed.selected) active->selected = *completed.selected;
            if (completed.restoring) finish(startup);
        } else if (completed.restoring) finish(startup);
        else {
            active->alternativeSelection = completed.selected;
            restore("inventory_outcome_unconfirmed");
        }
    }
    if (!action) return;
    const PlayerActions::Result result = action->status();
    if (!PlayerActions::terminal(result.state)) return;
    action.reset();
    if (!active || active->phase == Phase::Restore || active->prank) return;
    assert(active->animal);
    if (result.state == PlayerActions::State::Submitted || result.state == PlayerActions::State::Uncertain) {
        active->phase = Phase::Wait;
        active->deadline = Transactions::Clock::now() + feedWait;
        return;
    }
    attempts.notSent(active->animal->key, Transactions::Clock::now());
    assert(result.reason != nullptr);
    restore(result.reason);
}

bool AutoBreedFeature::feedingAvailable(const farming::Inventory& inventory, const breeding::Position& origin) const {
    for (const breeding::Animal& animal : animals)
        if (animal.ready && breeding::distanceSquared(animal.position, origin) <= breeding::nearbyRangeSquared &&
            breeding::foodSlot(inventory, animal.species)) return true;
    return false;
}

void AutoBreedFeature::begin(Startup& startup, void* player, Transactions::Session scope, const breeding::Position& origin) {
    const farming::Inventory inventory = startup.inventoryReader.automationInventory(player, InventoryReader::AutomationFields::Identity);
    std::optional<breeding::Animal> target;
    const Time now = Transactions::Clock::now();
    for (const breeding::Animal& animal : animals) {
        if (!animal.ready || breeding::distanceSquared(animal.position, origin) > breeding::nearbyRangeSquared || attempts.blocked(animal.key, now))
            continue;
        if (breeding::foodSlot(inventory, animal.species)) {
            target = animal;
            break;
        }
    }
    if (!target && (feedingAvailable(inventory, origin) || !breeding::rodSlot(inventory))) {
        nextScan = now + idlePeriod;
        return;
    }
    if (!target && !startup.playerActionPort.ready(PlayerActions::Kind::Attack)) {
        nextScan = now + idlePeriod;
        return;
    }
    const Actor identity = actor(startup, player);
    if (!identity.mode || !startup.inventoryTransactions.acquire(scope, owner)) return;
    active = Run{scope, identity, ++serial, startup.hotbarSelection.userSequence(), target, !target,
        inventory.selected, inventory.selected, inventory.slots[inventory.selected], {}, Phase::Prepare, now};
    error.clear();
}

void AutoBreedFeature::prepare(Startup& startup, const farming::Inventory& inventory) {
    assert(active);
    std::optional<uint16_t> source;
    if (active->prank) source = breeding::rodSlot(inventory);
    else source = breeding::foodSlot(inventory, active->animal->species);
    if (!source) {
        restore("food_unavailable");
        return;
    }
    const farming::Item& item = inventory.slots[*source];
    active->food = item;
    if (*source < Transactions::Position::hotbarSlots) {
        if (*source != inventory.selected) {
            enqueue(startup, Transactions::Select{static_cast<uint8_t>(*source), active->userSequence}, static_cast<uint8_t>(*source), false);
            return;
        }
        if (active->prank) active->phase = Phase::Prank;
        else active->phase = Phase::Feed;
        return;
    }
    const uint16_t destination = farming::workingSlot(inventory, active->original);
    const farming::Item& to = inventory.slots[destination];
    if (!to.identifier.empty() && to.networkId <= 0) {
        restore("destination_identity_unavailable");
        return;
    }
    Transactions::Transfer::Kind kind = Transactions::Transfer::Kind::WholeMove;
    uint16_t quantity = item.count;
    if (!to.identifier.empty()) {
        kind = Transactions::Transfer::Kind::Swap;
        quantity = 0;
    }
    const Transactions::Transfer transfer{kind, {{0, *source}, item.networkId, item.count},
        {{0, destination}, to.networkId, to.count}, quantity};
    enqueue(startup, transfer, {}, false);
}

void AutoBreedFeature::submit(Startup& startup, const breeding::Position& origin) {
    assert(active && !action);
    const Time now = Transactions::Clock::now();
    uint64_t target = 0;
    PlayerActions::Kind kind = PlayerActions::Kind::Interact;
    if (active->prank) {
        kind = PlayerActions::Kind::Attack;
        if (now < nextAttack) return;
        for (const breeding::Animal& animal : animals) {
            if (!breeding::prankTarget(animal.species) || breeding::distanceSquared(animal.position, origin) > breeding::nearbyRangeSquared) continue;
            target = animal.key;
            break;
        }
        nextAttack = now + attackPeriod;
    } else {
        assert(active->animal);
        if (!attempts.reserve(*active->animal, now)) {
            restore("recent_send_budget_full");
            return;
        }
        target = active->animal->key;
    }
    PlayerActions::Request request{active->scope.world, kind};
    request.targeting = PlayerActions::Targeting::ExplicitEntity;
    request.entity = target;
    request.click = {0, 0.5f, 0};
    request.permit = [this, &startup, id = active->id, target](void* player, void* client) {
        return permit(startup, player, client, id, target);
    };
    action = startup.playerActions.submit(std::move(request));
}

void AutoBreedFeature::restoreSlot(Startup& startup, void* player) {
    assert(active);
    const farming::Inventory inventory = startup.inventoryReader.automationInventory(player, InventoryReader::AutomationFields::Identity);
    if (inventory.selected == active->original || !farming::sameItem(inventory.slots[active->original], active->originalItem, false)) {
        finish(startup);
        return;
    }
    enqueue(startup, Transactions::Select{active->original, active->userSequence}, active->original, true);
}

void AutoBreedFeature::tick(Startup& startup, void* game) {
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
    try { update(startup, player, {revision, *connection}); }
    catch (const Error& failure) {
        if (failure.code != "inventory_unavailable" && failure.code != "inventory_wire" && failure.code != "player_position_unavailable") throw;
        error = failure.code;
        cancel(startup);
        if (active) active->phase = Phase::Restore;
    }
}

void AutoBreedFeature::update(Startup& startup, void* player, Transactions::Session scope) {
    const Time now = Transactions::Clock::now();
    if (lastUpdate != Time{} && now - lastUpdate > suspensionThreshold) pausedUntil = now + samplePeriod;
    lastUpdate = now;
    if (active && (active->scope != scope || active->actor != actor(startup, player) ||
        active->userSequence != startup.hotbarSelection.userSequence())) {
        finish(startup);
        pausedUntil = now + manualPause;
    }
    if (startup.inventoryPort.manualWindowOpen(scope.world)) {
        finish(startup);
        pausedUntil = now + manualPause;
        return;
    }
    if (now >= nextSample) {
        animals = startup.playerEnvironment.breedingAnimals(player);
        nextSample = now + samplePeriod;
        for (const breeding::Animal& animal : animals) attempts.observe(animal, now);
    }
    if (pending || action) return;
    const breeding::Position origin = startup.playerEnvironment.playerPosition(player).point;
    if (!active) {
        if (!enabled || now < pausedUntil || now < nextScan) return;
        nextScan = now + samplePeriod;
        begin(startup, player, scope, origin);
        return;
    }
    const uint8_t selected = startup.inventoryReader.selectedHotbar(player);
    if (active->alternativeSelection == selected) active->selected = selected;
    active->alternativeSelection.reset();
    if (active->selected != selected) {
        finish(startup);
        pausedUntil = now + manualPause;
        return;
    }
    if (active->phase != Phase::Restore && now - active->started > operationLimit) restore("breeding_operation_complete");
    if (active->phase == Phase::Restore) {
        restoreSlot(startup, player);
        return;
    }
    if (!active->prank) {
        const std::optional<breeding::Animal> current = refresh(startup, player, active->animal->key);
        if (!current || current->species != active->animal->species ||
            breeding::distanceSquared(current->position, origin) > breeding::nearbyRangeSquared) {
            restore("animal_unavailable");
            return;
        }
        if (active->phase == Phase::Wait) {
            if (current->inLove) {
                publish(*current);
                restore({});
            }
            else if (now >= active->deadline) restore("feed_observation_complete");
            return;
        }
        if (!current->ready) {
            restore("animal_no_longer_ready");
            return;
        }
        active->animal = *current;
    }
    if (active->phase == Phase::Prepare) {
        prepare(startup, startup.inventoryReader.automationInventory(player, InventoryReader::AutomationFields::Identity));
        return;
    }
    if (active->prank && feedingAvailable(startup.inventoryReader.automationInventory(player, InventoryReader::AutomationFields::Identity), origin)) {
        restore("feeding_priority");
        return;
    }
    submit(startup, origin);
}

void AutoBreedFeature::publish(const breeding::Animal& animal) {
    assert(active);
    Json row = object();
    setString(row.get(), "stage", "loveObserved");
    setString(row.get(), "species", std::string(breeding::identifier(animal.species)));
    cJSON_AddNumberToObject(row.get(), "x", animal.position[0]);
    cJSON_AddNumberToObject(row.get(), "y", animal.position[1]);
    cJSON_AddNumberToObject(row.get(), "z", animal.position[2]);
    history.record(active->scope.world, std::move(row));
}

Feature AutoBreedFeature::descriptor() {
    Feature feature{"autoBreed", "自动交配", "自动化",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
              return call.game.autoBreed.status(ready(call.game), call.game.playerActionPort.ready(PlayerActions::Kind::Attack));
          }}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
              call.game.autoBreed.toggle(call.game);
              return call.game.autoBreed.status(ready(call.game), call.game.playerActionPort.ready(PlayerActions::Kind::Attack));
          }}}};
    feature.reset = [](Startup& startup, FeatureReset reason) { startup.autoBreed.reset(startup, reason); };
    feature.tick = [](Startup& startup, void* game) { startup.autoBreed.tick(startup, game); };
    feature.scriptToggle = "toggleAutoBreed";
    feature.eventType = "breeding";
    feature.events = [](Startup& startup, const cJSON& arguments) {
        if (!ready(startup)) throw Error("event_observer_unavailable", "event_observer_unavailable");
        return startup.autoBreed.history.read(startup.worlds.revision(), cJSON_GetArrayItem(&arguments, 2)->valuestring,
            cJSON_GetArrayItem(&arguments, 3)->valuestring);
    };
    return feature;
}

}
