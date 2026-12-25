#include "HotbarRefillFeature.h"
#include "Startup.h"

namespace infinite::game {
namespace {
using Transactions = InventoryTransactions;
constexpr std::chrono::milliseconds sampleInterval{25};
}

bool HotbarRefillFeature::ready(const Startup& startup) {
    return startup.updateError.empty() && startup.worlds.ready() && startup.clients.ready() &&
        startup.inventoryPort.native.ready() && startup.inventoryReader.inspectionReady() &&
        startup.inventorySelection.ready() && startup.playerObservation.ready(PlayerObservation::Kind::Hud) &&
        startup.playerEnvironment.ready(PlayerEnvironment::Kind::Health);
}

Json HotbarRefillFeature::status(bool available) const {
    std::lock_guard lock(mutex);
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", available);
    cJSON_AddBoolToObject(result.get(), "enabled", enabled);
    cJSON_AddNumberToObject(result.get(), "completed", static_cast<double>(completed));
    cJSON_AddBoolToObject(result.get(), "pending", pending.has_value());
    setString(result.get(), "error", error);
    return result;
}

void HotbarRefillFeature::toggle(Startup& startup) {
    std::lock_guard lock(mutex);
    if (!enabled && !ready(startup)) throw Error("feature_unavailable", "快捷栏补货需要背包写入、界面和玩家生命值");
    enabled = !enabled;
    cancel(startup);
    error.clear();
}

void HotbarRefillFeature::cancel(Startup& startup) {
    if (pending) startup.inventoryTransactions.cancel(pending->ticket);
    policy.reset();
    nextSample = {};
}

void HotbarRefillFeature::reset(Startup& startup, FeatureReset reason) {
    std::lock_guard lock(mutex);
    if (reason == FeatureReset::Session) enabled = false;
    cancel(startup);
}

void HotbarRefillFeature::collect(Startup& startup) {
    if (!pending) return;
    const std::optional<Transactions::Result> result = startup.inventoryTransactions.takeResult(pending->ticket);
    if (!result) return;
    if (result->state == Transactions::State::Confirmed) {
        ++completed;
        error.clear();
        const Transactions::Transfer& move = pending->move;
        startup.inventorySelection.refilled(pending->world, move.source.position.slot,
            move.destination.position.slot, move.quantity);
    } else if (!result->error.empty()) {
        error = result->error;
    } else if (result->state == Transactions::State::Ambiguous || result->state == Transactions::State::Rejected) {
        error = "inventory_outcome_unconfirmed";
    } else if (result->state == Transactions::State::Fenced) {
        error = "source_fenced";
    } else if (result->state == Transactions::State::NotSubmitted) {
        error = "inventory_request_not_sent";
    }
    pending.reset();
    policy.reset();
}

void HotbarRefillFeature::tick(Startup& startup, void* game) {
    std::lock_guard lock(mutex);
    collect(startup);
    if (!enabled) return;
    if (!startup.authentication.authorized()) {
        enabled = false;
        cancel(startup);
        return;
    }
    const uint64_t world = startup.worlds.revision();
    const std::optional<uint64_t> connection = startup.worlds.connectionGeneration(world);
    if (!startup.visibleWorld || !connection || startup.inventoryPort.manualWindowOpen(world)) {
        cancel(startup);
        return;
    }
    if (pending) return;
    if (startup.inventoryTransactions.hasWork({world, *connection})) {
        policy.reset();
        return;
    }
    const Transactions::Time now = Transactions::Clock::now();
    if (now < nextSample) return;
    nextSample = now + sampleInterval;
    void* client = startup.clients.primary(game);
    void* player = nullptr;
    if (client && startup.playerObservation.controlAllowed(client)) player = startup.clients.player(client);
    if (!player || startup.playerEnvironment.actorFacts(player).health <= 0) {
        policy.reset();
        return;
    }
    try {
        const HotbarRefill::Snapshot snapshot = startup.inventoryReader.refillSnapshot(player, policy.watchedItemId());
        const std::optional<Transactions::Transfer> move = policy.observe(snapshot, now, startup.inventoryTransactions.stackFences());
        if (!move) return;
        const Transactions::EnqueueResult admitted = startup.inventoryTransactions.enqueue(
            {world, *connection}, Transactions::Owner::HotbarRefill, *move);
        if (admitted.admission == Transactions::Admission::Queued) {
            pending = Pending{*admitted.ticket, world, *move};
            error.clear();
        } else if (admitted.admission == Transactions::Admission::Fenced) {
            error = "source_fenced";
        }
    } catch (const Error& failure) {
        if (failure.code != "inventory_unavailable" && failure.code != "inventory_wire") throw;
        error = failure.code;
        policy.reset();
    }
}

Feature HotbarRefillFeature::descriptor() {
    Feature feature{"hotbarRefill", "快捷栏补货", "容器",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
              return call.game.hotbarRefill.status(ready(call.game));
          }}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
              call.game.hotbarRefill.toggle(call.game);
              return call.game.hotbarRefill.status(ready(call.game));
          }}}};
    feature.reset = [](Startup& startup, FeatureReset reason) { startup.hotbarRefill.reset(startup, reason); };
    feature.tick = [](Startup& startup, void* game) { startup.hotbarRefill.tick(startup, game); };
    feature.scriptToggle = "toggleHotbarRefill";
    return feature;
}

}
