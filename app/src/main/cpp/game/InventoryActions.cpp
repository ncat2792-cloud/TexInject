#include "InventoryActions.h"
#include "Startup.h"
#include <charconv>
#include <cassert>

namespace infinite::game {
namespace {
using Transactions = InventoryTransactions;

Json failed(const std::string& error) {
    Json result = object();
    setString(result.get(), "state", "failed");
    setString(result.get(), "error", error);
    return result;
}

uint64_t receipt(const std::string& text) {
    uint64_t value;
    const char* end = text.data() + text.size();
    const std::from_chars_result result = std::from_chars(text.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end || value == 0)
        throw Error("script_argument", "无效的背包操作票据");
    return value;
}

Transactions::Slot requestedSlot(const cJSON& input, const char* key) {
    const cJSON* row = cJSON_GetObjectItemCaseSensitive(&input, key);
    const int64_t slot = integerField(row, "slot");
    const int64_t id = integerField(row, "networkId");
    const int64_t count = integerField(row, "count");
    if (slot < 0 || slot >= Transactions::Position::playerSlots || id < 0 || id > INT32_MAX ||
        count < 0 || count > UINT8_MAX || (count == 0) != (id == 0))
        throw Error("script_argument", "无效的背包物品标识");
    return {{Transactions::Position::playerInventory, static_cast<uint16_t>(slot)},
        static_cast<int32_t>(id), static_cast<uint16_t>(count)};
}

void appendSlot(cJSON& result, const char* name, const Transactions::Slot& slot) {
    cJSON* row = cJSON_AddObjectToObject(&result, name);
    cJSON_AddNumberToObject(row, "slot", slot.position.slot);
    cJSON_AddNumberToObject(row, "networkId", slot.stackId);
    cJSON_AddNumberToObject(row, "count", slot.count);
}

}

Json InventoryActions::submit(Startup& startup, const cJSON& request) {
    const std::string owner = stringField(&request, "owner");
    const uint64_t world = receipt(stringField(&request, "worldRevision"));
    const std::string operation = stringField(&request, "operation");
    const Transactions::Slot source = requestedSlot(request, "source");
    const Transactions::Slot destination = requestedSlot(request, "destination");
    const int64_t quantity = integerField(&request, "quantity");
    if (quantity < 0 || quantity > UINT8_MAX) throw Error("script_argument", "无效的搬运数量");
    Transactions::Transfer::Kind kind;
    if (operation == "move") kind = Transactions::Transfer::Kind::WholeMove;
    else if (operation == "transfer") kind = Transactions::Transfer::Kind::Move;
    else if (operation == "swap") kind = Transactions::Transfer::Kind::Swap;
    else throw Error("script_argument", "未知的背包操作");
    if (source.position == destination.position) return failed("same_slot");
    if (operation != "transfer" && (source.position.slot < Transactions::Position::hotbarSlots ||
        destination.position.slot >= Transactions::Position::hotbarSlots)) return failed("unsupported_slot_range");
    if (operation == "move" && destination.count != 0) return failed("destination_occupied");
    if (operation == "swap" && destination.count == 0) return failed("destination_empty");
    const Transactions::Transfer transfer{kind, source, destination, static_cast<uint16_t>(quantity)};
    uint16_t moved = source.count;
    if (operation != "swap") moved = static_cast<uint16_t>(quantity);
    return enqueue(startup, owner, world, transfer, moved, operation == "swap");
}

Json InventoryActions::select(Startup& startup, const cJSON& request) {
    const std::string owner = stringField(&request, "owner");
    const uint64_t world = receipt(stringField(&request, "worldRevision"));
    const int64_t slot = integerField(&request, "slot");
    if (slot < 0 || slot >= Transactions::Position::hotbarSlots)
        throw Error("script_argument", "快捷栏槽位超出范围");
    if (!startup.hotbarSelection.ready() || !startup.inventoryReader.ready()) return failed("hotbar_selection_unavailable");
    return enqueue(startup, owner, world,
        Transactions::Select{static_cast<uint8_t>(slot), startup.hotbarSelection.userSequence()}, 0, false);
}

Json InventoryActions::enqueue(Startup& startup, const std::string& owner, uint64_t world,
    const Transactions::Operation& operation, uint16_t moved, bool swapped) {
    const std::optional<uint64_t> connection = startup.worlds.connectionGeneration(world);
    if (!connection || world != startup.worlds.revision()) return failed("world_changed");
    const Transactions::Select* selection = std::get_if<Transactions::Select>(&operation);
    if (!selection && (!startup.inventoryPort.native.ready() || !startup.inventoryReader.inspectionReady()))
        return failed("inventory_move_unavailable");
    std::lock_guard lock(mutex);
    Lane lane = Lane::Transfer;
    if (selection) lane = Lane::Selection;
    const std::pair<std::string, Lane> key{owner, lane};
    const Jobs::iterator previous = jobs.find(key);
    if (previous != jobs.end() && !previous->second.result) {
        previous->second.result = startup.inventoryTransactions.takeResult(previous->second.ticket);
        if (!previous->second.result) return failed("inventory_busy");
    }
    const Transactions::EnqueueResult enqueued = startup.inventoryTransactions.enqueue({world, *connection},
        Transactions::Owner::Script, operation, Transactions::Clock::now() + std::chrono::seconds(2));
    using Admission = Transactions::Admission;
    switch (enqueued.admission) {
    case Admission::Busy: return failed("inventory_busy");
    case Admission::Unavailable: return failed("inventory_unavailable");
    case Admission::Invalid: return failed("invalid_inventory_request");
    case Admission::Fenced:
        if (selection) return failed("hotbar_selection_unconfirmed");
        return failed("source_fenced");
    case Admission::Queued: break;
    }
    Job next{*enqueued.ticket, world, moved, swapped, false, std::nullopt};
    if (selection) next.selection = *selection;
    jobs.insert_or_assign(key, next);
    return response(next, Transactions::State::Queued);
}

Json InventoryActions::response(const Job& job, Transactions::State state) {
    using State = Transactions::State;
    Json result = object();
    setString(result.get(), "ticket", std::to_string(job.ticket.sequence));
    const char* label;
    switch (state) {
    case State::Queued: label = "queued"; break;
    case State::Preparing: label = "opening"; break;
    case State::WaitingForAck: case State::WaitingForReadback: label = "waiting"; break;
    case State::Confirmed: label = "complete"; break;
    case State::Cancelled: label = "cancelled"; break;
    case State::Ambiguous: label = "indeterminate"; break;
    case State::Rejected: label = "indeterminate"; break;
    case State::NotSubmitted: case State::Fenced: label = "failed"; break;
    }
    if (job.selection) {
        cJSON_AddNumberToObject(result.get(), "slot", job.selection->hotbarSlot);
        if (state == State::Confirmed) label = "observed";
        if (state == State::WaitingForReadback) label = "issued";
    }
    if (job.cancelling && (state == State::WaitingForAck || state == State::WaitingForReadback)) label = "cancelling";
    setString(result.get(), "state", label);
    if (state == State::Ambiguous || state == State::Rejected) {
        if (job.selection) setString(result.get(), "error", "hotbar_readback_unconfirmed");
        else setString(result.get(), "error", "inventory_outcome_unconfirmed");
    }
    if (state == State::NotSubmitted) {
        assert(job.result);
        std::string error = job.result->error;
        if (error.empty()) error = "inventory_request_not_sent";
        setString(result.get(), "error", error);
    }
    if (state == State::Fenced) setString(result.get(), "error", "source_fenced");
    if (state != State::Confirmed) return result;
    assert(job.result && job.result->evidence);
    if (job.selection) {
        cJSON_AddNumberToObject(result.get(), "selectedSlot", job.selection->hotbarSlot);
        setString(result.get(), "worldRevision", std::to_string(job.world));
        return result;
    }
    cJSON_AddNumberToObject(result.get(), "moved", job.moved);
    if (job.swapped) cJSON_AddTrueToObject(result.get(), "swapped");
    cJSON* after = cJSON_AddObjectToObject(result.get(), "after");
    setString(after, "worldRevision", std::to_string(job.world));
    const Transactions::SlotPair& pair = std::get<Transactions::SlotPair>(*job.result->evidence);
    appendSlot(*after, "source", pair.source);
    appendSlot(*after, "destination", pair.destination);
    return result;
}

Json InventoryActions::state(Startup& startup, const cJSON& request, bool cancel, Lane lane) {
    const std::string owner = stringField(&request, "owner");
    const uint64_t ticket = receipt(stringField(&request, "ticket"));
    std::lock_guard lock(mutex);
    const Jobs::iterator found = jobs.find({owner, lane});
    if (found == jobs.end() || found->second.ticket.sequence != ticket) return failed("unknown_ticket");
    Job& job = found->second;
    if (cancel) {
        startup.inventoryTransactions.cancel(job.ticket);
        if (job.selection) startup.inventoryTransactions.interruptSelection(job.ticket);
        else job.cancelling = true;
    }
    startup.inventoryTransactions.tick(Transactions::Clock::now(), {});
    if (!job.result) job.result = startup.inventoryTransactions.takeResult(job.ticket);
    if (job.result) return response(job, job.result->state);
    const std::optional<Transactions::State> current = startup.inventoryTransactions.state(job.ticket);
    assert(current);
    return response(job, *current);
}

void InventoryActions::retire(Startup& startup, const std::string& owner) {
    std::lock_guard lock(mutex);
    for (Jobs::value_type& entry : jobs) {
        if (entry.first.first != owner) continue;
        Job& job = entry.second;
        startup.inventoryTransactions.cancel(job.ticket);
        if (job.selection) startup.inventoryTransactions.interruptSelection(job.ticket);
        job.retired = true;
    }
}

void InventoryActions::reset(Startup& startup) {
    std::lock_guard lock(mutex);
    for (Jobs::value_type& entry : jobs) startup.inventoryTransactions.cancel(entry.second.ticket);
}

void InventoryActions::collect(Startup& startup) {
    std::lock_guard lock(mutex);
    for (Jobs::iterator entry = jobs.begin(); entry != jobs.end();) {
        Job& job = entry->second;
        if (!job.result) job.result = startup.inventoryTransactions.takeResult(job.ticket);
        if (job.retired && job.result) entry = jobs.erase(entry);
        else ++entry;
    }
}

Feature InventoryActions::descriptor() {
    Feature feature{"inventoryActions", "背包写入", "容器",
        {{"status", ControlAccess::Script, [](const FeatureCall& call) {
              Json result = object();
              const bool move = call.game.inventoryPort.native.ready() && call.game.inventoryReader.inspectionReady();
              const bool selection = call.game.hotbarSelection.ready() && call.game.inventoryReader.ready();
              cJSON_AddBoolToObject(result.get(), "ready", move || selection);
              cJSON_AddBoolToObject(result.get(), "move", move);
              cJSON_AddBoolToObject(result.get(), "selection", selection);
              return result;
          }}},
        {{"submit", ControlAccess::Script, [](const FeatureCall& call) {
              return call.game.inventoryActions.submit(call.game, *call.args);
          }, false, true},
         {"select", ControlAccess::Script, [](const FeatureCall& call) {
              return call.game.inventoryActions.select(call.game, *call.args);
          }, false, true},
         {"state", ControlAccess::Script, [](const FeatureCall& call) {
              return call.game.inventoryActions.state(call.game, *call.args, false, Lane::Transfer);
          }, false, true},
         {"cancel", ControlAccess::Script, [](const FeatureCall& call) {
              return call.game.inventoryActions.state(call.game, *call.args, true, Lane::Transfer);
          }, false, true},
         {"selectionState", ControlAccess::Script, [](const FeatureCall& call) {
              return call.game.inventoryActions.state(call.game, *call.args, false, Lane::Selection);
          }, false, true},
         {"selectionCancel", ControlAccess::Script, [](const FeatureCall& call) {
              return call.game.inventoryActions.state(call.game, *call.args, true, Lane::Selection);
          }, false, true},
         {"retire", ControlAccess::Public, [](const FeatureCall& call) {
              call.game.inventoryActions.retire(call.game, stringField(call.args, "owner"));
              return object();
          }, false, true}}};
    feature.reset = [](Startup& startup, FeatureReset) { startup.inventoryActions.reset(startup); };
    feature.tick = [](Startup& startup, void*) { startup.inventoryActions.collect(startup); };
    return feature;
}

}
