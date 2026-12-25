#include "AutoToolFeature.h"
#include "Startup.h"
#include "BlockData.h"
#include <algorithm>
#include <cassert>
#include <vector>

namespace infinite::game {
namespace {
using Transactions = InventoryTransactions;
constexpr Transactions::Owner owner = Transactions::Owner::AutoTool;
constexpr std::chrono::milliseconds scoreInterval{100};
constexpr std::chrono::seconds queueLimit{2};
}

bool AutoToolFeature::ready(const Startup& startup) {
    return startup.updateError.empty() && startup.miningObservation.ready() && startup.clients.ready() &&
        startup.worlds.ready() && startup.inventoryReader.miningReady() && startup.inventoryReader.inspectionReady() &&
        startup.inventoryPort.native.ready() && startup.hotbarSelection.ready() &&
        startup.playerEnvironment.ready(PlayerEnvironment::Kind::Blocks) &&
        startup.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial) &&
        startup.playerObservation.ready(PlayerObservation::Kind::Hud);
}

Json AutoToolFeature::status(bool available) const {
    std::lock_guard lock(mutex);
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", available);
    cJSON_AddBoolToObject(result.get(), "enabled", enabled);
    cJSON_AddBoolToObject(result.get(), "working", original.has_value() || pending.has_value());
    cJSON_AddBoolToObject(result.get(), "backpackBlocked", backpackBlocked);
    setString(result.get(), "error", error);
    return result;
}

void AutoToolFeature::toggle(Startup& startup) {
    std::lock_guard lock(mutex);
    if (!enabled && !ready(startup)) throw Error("feature_unavailable", "自动工具需要原生采掘、背包搬运和快捷栏选择");
    enabled = !enabled;
    if (!enabled) cancel(startup);
    error.clear();
}

void AutoToolFeature::cancel(Startup& startup) {
    movedSlot.reset();
    if (!pending) return;
    startup.inventoryTransactions.cancel(pending->ticket);
    if (pending->work != Work::Move) startup.inventoryTransactions.interruptSelection(pending->ticket);
}

void AutoToolFeature::release(Startup& startup) {
    startup.inventoryTransactions.release(owner);
    original.reset();
    automatic.reset();
    movedSlot.reset();
    nextScore = {};
    backpackBlocked = false;
}

void AutoToolFeature::reset(Startup& startup, FeatureReset reason) {
    std::lock_guard lock(mutex);
    cancel(startup);
    if (reason == FeatureReset::Session) enabled = false;
    if (reason != FeatureReset::Pause) release(startup);
    suppressed = false;
}

void AutoToolFeature::collect(Startup& startup) {
    if (!pending) return;
    const std::optional<Transactions::Result> result = startup.inventoryTransactions.takeResult(pending->ticket);
    if (!result) return;
    const Pending completed = *pending;
    pending.reset();
    if (completed.world != startup.worlds.revision()) return;
    if (result->state == Transactions::State::Confirmed) {
        error.clear();
        if (completed.work == Work::Move) movedSlot = completed.slot;
        if (completed.work == Work::Select) {
            automatic = completed.slot;
            movedSlot.reset();
        }
        if (completed.work == Work::Restore) release(startup);
        nextScore = {};
        return;
    }
    error = result->error;
    if (error.empty()) {
        if (result->state == Transactions::State::NotSubmitted) error = "inventory_request_not_sent";
        if (result->state == Transactions::State::Fenced) error = "source_fenced";
        if (result->state == Transactions::State::Ambiguous || result->state == Transactions::State::Rejected)
            error = "inventory_outcome_unconfirmed";
    }
    if (completed.work == Work::Move) backpackBlocked = true;
    if (completed.work == Work::Select) {
        automatic = completed.slot;
        suppressed = true;
    }
    if (completed.work == Work::Restore) release(startup);
}

bool AutoToolFeature::enqueue(Startup& startup, Transactions::Session scope,
    const Transactions::Operation& operation, Work work, uint8_t slot) {
    const Transactions::EnqueueResult admitted = startup.inventoryTransactions.enqueue(scope, owner, operation,
        Transactions::Clock::now() + queueLimit);
    using Admission = Transactions::Admission;
    if (admitted.admission == Admission::Queued) {
        pending = Pending{*admitted.ticket, scope.world, work, slot};
        return true;
    }
    if (admitted.admission == Admission::Invalid) throw Error("auto_tool_contract", "自动工具生成了无效背包事务");
    if (admitted.admission == Admission::Fenced) error = "inventory_outcome_unconfirmed";
    return false;
}

void AutoToolFeature::restore(Startup& startup, Transactions::Session scope, uint8_t selected) {
    assert(original);
    if (selected == *original) {
        release(startup);
        return;
    }
    assert(automatic == selected);
    if (!startup.inventoryTransactions.acquire(scope, owner)) return;
    enqueue(startup, scope, Transactions::Select{*original, sequence}, Work::Restore, *original);
}

void AutoToolFeature::score(Startup& startup, void* client, void* player, const MiningObservation::Pulse& pulse,
    Transactions::Session scope) {
    PlayerEnvironment& environment = startup.playerEnvironment;
    void* dimension = reinterpret_cast<void*(*)(void*)>(environment.dimension)(player);
    const PlayerEnvironment::BlockSource source = environment.openBlocks(client, dimension);
    if (source.error) {
        error = source.error;
        return;
    }
    const PlayerEnvironment::BlockView block = environment.readBlock(source,
        {pulse.position.x, pulse.position.y, pulse.position.z});
    if (block.error) {
        error = block.error;
        return;
    }
    const void* legacy = field<const void*>(block.block, abi::PlayerEnvironment_blockLegacy);
    const std::string identifier = blockIdentifier(legacy);
    const ToolInventory inventory = startup.inventoryReader.tools(player, block.block, !backpackBlocked);
    const std::optional<uint16_t> best = bestTool(identifier, inventory, !backpackBlocked);
    if (!best || *best == inventory.selected) return;
    if (*best < Transactions::Position::hotbarSlots) {
        enqueue(startup, scope, Transactions::Select{static_cast<uint8_t>(*best), sequence}, Work::Select,
            static_cast<uint8_t>(*best));
        return;
    }
    const std::optional<uint16_t> destination = toolDestination(inventory, *original);
    if (!destination) return;
    const ToolCandidate& from = inventory.slots[*best];
    const ToolCandidate& to = inventory.slots[*destination];
    if (!to.identifier.empty() && (to.stackId <= 0 || to.count == 0)) {
        error = "destination_identity_unavailable";
        backpackBlocked = true;
        return;
    }
    Transactions::Transfer::Kind kind = Transactions::Transfer::Kind::WholeMove;
    uint16_t quantity = from.count;
    if (!to.identifier.empty()) {
        kind = Transactions::Transfer::Kind::Swap;
        quantity = 0;
    }
    const Transactions::Transfer move{kind,
        {{Transactions::Position::playerInventory, *best}, from.stackId, from.count},
        {{Transactions::Position::playerInventory, *destination}, to.stackId, to.count}, quantity};
    if (!enqueue(startup, scope, move, Work::Move, static_cast<uint8_t>(*destination))) backpackBlocked = true;
}

void AutoToolFeature::tick(Startup& startup, void* game) {
    std::lock_guard lock(mutex);
    collect(startup);
    if (!enabled && !original && !pending) return;
    if (!startup.visibleWorld || !startup.authentication.authorized()) {
        cancel(startup);
        return;
    }
    const uint64_t revision = startup.worlds.revision();
    const std::optional<uint64_t> connection = startup.worlds.connectionGeneration(revision);
    if (!connection) return;
    void* client = startup.clients.primary(game);
    void* player = nullptr;
    if (client && startup.playerObservation.controlAllowed(client)) player = startup.clients.player(client);
    if (!player) return;
    try { update(startup, client, player, revision, *connection); }
    catch (const Error& failure) {
        if (failure.code != "inventory_unavailable" && failure.code != "inventory_wire") throw;
        error = failure.code;
        cancel(startup);
    }
}

void AutoToolFeature::update(Startup& startup, void* client, void* player, uint64_t revision, uint64_t connection) {
    const MiningObservation::Sample observed = startup.miningObservation.sample(revision, player);
    const Actor identity{field<uintptr_t>(player, abi::Actor_registryOffset), observed.mode,
        field<uint32_t>(player, abi::Actor_entityOffset)};
    const uint64_t userSequence = startup.hotbarSelection.userSequence();
    const std::optional<MiningObservation::Pulse>& pulse = observed.pulse;
    if (original && (world != revision || actor != identity || sequence != userSequence ||
        startup.inventoryPort.manualWindowOpen(revision))) {
        cancel(startup);
        release(startup);
        suppressed = pulse.has_value();
    }
    const bool active = enabled && pulse.has_value();
    if (!active) suppressed = false;
    if (pending) {
        if (pending->work == Work::Restore && active) cancel(startup);
        if (pending->work != Work::Restore && !active) cancel(startup);
        return;
    }
    const uint8_t selected = startup.inventoryReader.selectedHotbar(player);
    if (original && automatic != selected) {
        release(startup);
        suppressed = active;
    }
    const Transactions::Session scope{revision, connection};
    if (!active) {
        if (original) restore(startup, scope, selected);
        return;
    }
    if (suppressed || startup.inventoryPort.manualWindowOpen(revision)) return;
    if (!startup.inventoryTransactions.acquire(scope, owner)) return;
    if (!original) {
        original = automatic = selected;
        world = revision;
        actor = identity;
        sequence = userSequence;
        backpackBlocked = false;
    }
    if (movedSlot) {
        const uint8_t target = *movedSlot;
        movedSlot.reset();
        if (target != selected) {
            enqueue(startup, scope, Transactions::Select{target, sequence}, Work::Select, target);
            return;
        }
        automatic = target;
    }
    const Transactions::Time now = Transactions::Clock::now();
    if (now < nextScore) return;
    nextScore = now + scoreInterval;
    score(startup, client, player, *pulse, scope);
}

Feature AutoToolFeature::descriptor() {
    Feature feature{"autoTool", "自动工具", "自动化",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
              return call.game.autoTool.status(ready(call.game));
          }}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
              call.game.autoTool.toggle(call.game);
              return call.game.autoTool.status(ready(call.game));
          }},
         {"rankTools", ControlAccess::Authorized, [](const FeatureCall& call) {
              return rankTools(call.game, *call.args);
          }, false, true}}};
    feature.reset = [](Startup& startup, FeatureReset reason) { startup.autoTool.reset(startup, reason); };
    feature.tick = [](Startup& startup, void* game) { startup.autoTool.tick(startup, game); };
    feature.scriptToggle = "toggleAutoTool";
    return feature;
}

Json AutoToolFeature::rankTools(Startup& startup, const cJSON& request) {
    constexpr int32_t horizontalLimit = 30000000;
    constexpr int32_t verticalLimit = 4096;
    constexpr int32_t minimumDurability = 5;
    const int64_t x = integerField(&request, "x");
    const int64_t y = integerField(&request, "y");
    const int64_t z = integerField(&request, "z");
    if (x < -horizontalLimit || x > horizontalLimit || y < -verticalLimit || y > verticalLimit ||
        z < -horizontalLimit || z > horizontalLimit)
        throw Error("script_argument", "工具评分方块坐标超出范围");
    const cJSON* backpackItem = cJSON_GetObjectItemCaseSensitive(&request, "includeBackpack");
    const bool includeBackpack = !backpackItem || cJSON_IsTrue(backpackItem);
    const std::string expectedWorld = optionalString(&request, "worldRevision");

    const uint64_t session = startup.authentication.resourceGeneration();
    const uint64_t revision = startup.worlds.revision();
    if (!expectedWorld.empty() && expectedWorld != std::to_string(revision)) {
        Json result = object();
        cJSON_AddFalseToObject(result.get(), "ready");
        setString(result.get(), "error", "world_changed");
        setString(result.get(), "worldRevision", std::to_string(revision));
        return result;
    }
    if (!startup.inventoryReader.miningReady() || !startup.inventoryReader.inspectionReady() ||
        !startup.playerEnvironment.ready(PlayerEnvironment::Kind::Blocks) ||
        !startup.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial)) {
        Json result = object();
        cJSON_AddFalseToObject(result.get(), "ready");
        setString(result.get(), "error", "tool_ranking_unavailable");
        setString(result.get(), "worldRevision", std::to_string(revision));
        return result;
    }

    Json result = startup.update.read([&](void* game) {
        startup.worlds.requireRevision(revision);
        void* client = startup.clients.primary(game);
        void* player = client ? startup.clients.player(client) : nullptr;
        if (!player) {
            Json empty = object();
            cJSON_AddFalseToObject(empty.get(), "ready");
            setString(empty.get(), "error", "player_unavailable");
            setString(empty.get(), "worldRevision", std::to_string(revision));
            return empty;
        }
        PlayerEnvironment& environment = startup.playerEnvironment;
        void* dimension = reinterpret_cast<void*(*)(void*)>(environment.dimension)(player);
        const PlayerEnvironment::BlockSource source = environment.openBlocks(client, dimension);
        if (source.error) {
            Json failed = object();
            cJSON_AddFalseToObject(failed.get(), "ready");
            setString(failed.get(), "error", source.error);
            setString(failed.get(), "worldRevision", std::to_string(revision));
            return failed;
        }
        const PlayerEnvironment::BlockView block = environment.readBlock(source,
            {static_cast<int32_t>(x), static_cast<int32_t>(y), static_cast<int32_t>(z)});
        if (block.error) {
            Json failed = object();
            cJSON_AddFalseToObject(failed.get(), "ready");
            setString(failed.get(), "error", block.error);
            setString(failed.get(), "worldRevision", std::to_string(revision));
            return failed;
        }
        const void* legacy = field<const void*>(block.block, abi::PlayerEnvironment_blockLegacy);
        const std::string identifier = blockIdentifier(legacy);
        const ToolInventory inventory = startup.inventoryReader.tools(player, block.block, includeBackpack);
        const std::optional<uint16_t> best = bestTool(identifier, inventory, includeBackpack);
        const bool shovel = shovelBlock(identifier);
        const uint16_t limit = includeBackpack ? Transactions::Position::playerSlots : Transactions::Position::hotbarSlots;

        std::vector<uint16_t> order;
        for (uint16_t slot = 0; slot < limit; ++slot) {
            const ToolCandidate& item = inventory.slots[slot];
            if (item.identifier.empty() || item.progress <= 0) continue;
            if (item.remainingDurability > 0 && item.remainingDurability < minimumDurability) continue;
            if (shovel && !item.identifier.ends_with("_shovel")) continue;
            if (slot >= Transactions::Position::hotbarSlots && (item.stackId <= 0 || item.count == 0)) continue;
            order.push_back(slot);
        }
        std::sort(order.begin(), order.end(), [&](uint16_t left, uint16_t right) {
            if (inventory.slots[left].progress != inventory.slots[right].progress)
                return inventory.slots[left].progress > inventory.slots[right].progress;
            return left < right;
        });

        Json ranked = object();
        cJSON_AddTrueToObject(ranked.get(), "ready");
        setString(ranked.get(), "worldRevision", std::to_string(revision));
        cJSON_AddNumberToObject(ranked.get(), "selectedSlot", inventory.selected);
        if (best) cJSON_AddNumberToObject(ranked.get(), "bestSlot", *best);
        else cJSON_AddNullToObject(ranked.get(), "bestSlot");
        cJSON* blockObj = cJSON_AddObjectToObject(ranked.get(), "block");
        setString(blockObj, "id", identifier);
        cJSON_AddNumberToObject(blockObj, "x", static_cast<double>(x));
        cJSON_AddNumberToObject(blockObj, "y", static_cast<double>(y));
        cJSON_AddNumberToObject(blockObj, "z", static_cast<double>(z));
        cJSON* candidates = cJSON_AddArrayToObject(ranked.get(), "candidates");
        for (uint16_t slot : order) {
            const ToolCandidate& item = inventory.slots[slot];
            cJSON* row = cJSON_CreateObject();
            cJSON_AddNumberToObject(row, "slot", slot);
            setString(row, "id", item.identifier);
            cJSON_AddNumberToObject(row, "progress", item.progress);
            cJSON_AddNumberToObject(row, "remainingDurability", item.remainingDurability);
            cJSON_AddNumberToObject(row, "count", item.count);
            cJSON_AddNumberToObject(row, "networkId", item.stackId);
            cJSON_AddBoolToObject(row, "hotbar", slot < Transactions::Position::hotbarSlots);
            cJSON_AddItemToArray(candidates, row);
        }
        return ranked;
    }, std::chrono::seconds(1));
    startup.authentication.publishResources(session, [&] { startup.worlds.requireRevision(revision); });
    return result;
}

}
