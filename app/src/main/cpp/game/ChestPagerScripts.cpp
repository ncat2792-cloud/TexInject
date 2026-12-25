#include "ChestPagerFeature.h"
#include "Startup.h"
#include <cassert>

namespace infinite::game {
namespace {
Json readError(std::string_view code, bool enabled) {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", false);
    cJSON_AddBoolToObject(result.get(), "enabled", enabled);
    setString(result.get(), "error", std::string(code));
    return result;
}
const char* actionError(std::string_view code) {
    if (code == "chest_ticket") return "unknown_ticket";
    if (code == "chest_session") return "session_changed";
    if (code == "chest_busy") return "pager_busy";
    if (code == "chest_page") return "page_out_of_range";
    if (code == "chest_page_unavailable") return "page_unavailable";
    if (code == "chest_slot") return "slot_out_of_range";
    if (code == "chest_same_slot") return "same_slot";
    if (code == "chest_source") return "source_changed";
    if (code == "chest_destination") return "incompatible_destination";
    if (code == "chest_full") return "destination_full";
    if (code == "chest_revision") return "snapshot_changed";
    if (code == "chest_argument") return "invalid_request";
    return nullptr;
}
}

Json ChestPagerFeature::scriptRead(std::string_view name, const cJSON& arguments, std::string_view caller) const {
    std::lock_guard lock(mutex);
    if (!enabled) return readError("disabled", false);
    if (session == 0 || cleanup) return readError("no_session", true);
    if (phase != Visit::Ready || !container) return readError("opening", true);
    const bool busy = pending || !moves.empty() || intent;
    if ((name == "page" || name == "inventory" || name == "window") && busy && !preloading)
        return readError("pager_busy", true);
    try {
        Json value = read(true, name, &arguments, caller);
        if (name == "page" && !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(value.get(), "ready"))) {
            const std::string state = stringField(value.get(), "state");
            return readError("page_" + state, true);
        }
        if (name == "inventory" && backpack.empty()) return readError("inventory_unavailable", true);
        return value;
    } catch (const Error& error) {
        if (error.code == "chest_session") return readError("session_changed", true);
        if (error.code == "chest_page") return readError("page_out_of_range", true);
        if (error.code == "chest_argument") return readError("invalid_request", true);
        throw;
    }
}

Json ChestPagerFeature::script(Startup& startup, const cJSON& arguments) {
    const std::string caller = stringField(&arguments, "owner");
    assert(!caller.empty());
    const std::string operation = stringField(&arguments, "command");
    if (operation == "status" || operation == "pages" || operation == "page" || operation == "window" ||
        operation == "inventory") return scriptRead(operation, arguments, caller);
    try {
        if (operation == "moveStatus") return query(ready(startup), operation, &arguments, caller);
        if (operation == "take" || operation == "put" || operation == "move" || operation == "cancel")
            return command(startup.inventoryTransactions, operation, arguments, caller);
    } catch (const Error& failure) {
        const char* code = actionError(failure.code);
        if (!code) throw;
        Json result = object();
        setString(result.get(), "state", "failed");
        setString(result.get(), "error", code);
        cJSON_AddNumberToObject(result.get(), "acknowledged", 0);
        cJSON_AddNumberToObject(result.get(), "moved", 0);
        return result;
    }
    throw Error("chest_argument", "未知分页箱子脚本操作");
}

Json ChestPagerFeature::retireOwner(Startup& startup, const cJSON& arguments) {
    const std::string caller = stringField(&arguments, "owner");
    assert(!caller.empty());
    std::lock_guard lock(mutex);
    if (caller == operationOwner) {
        stop(startup.inventoryTransactions);
        operationRetired = true;
    }
    results.erase(caller);
    return object();
}

void ChestPagerFeature::publish() {
    if (order == 0 || operationRetired) return;
    results.insert_or_assign(operationOwner, result());
}

void ChestPagerFeature::event(std::string_view stage) {
    Json fields = object();
    setString(fields.get(), "stage", std::string(stage));
    setString(fields.get(), "session", std::to_string(session));
    setString(fields.get(), "revision", std::to_string(revision));
    cJSON_AddNumberToObject(fields.get(), "page", active);
    if (stage == "transferSettled") {
        assert(!moves.empty());
        const chest::Move& move = moves.front();
        setString(fields.get(), "operation", move.swap ? "swap" : "move");
        cJSON* from = cJSON_AddObjectToObject(fields.get(), "from");
        cJSON* to = cJSON_AddObjectToObject(fields.get(), "to");
        for (const std::pair<cJSON*, chest::Address>& value : {std::pair{from, move.source}, std::pair{to, move.destination}}) {
            if (value.second.page < 0) cJSON_AddNullToObject(value.first, "page");
            else cJSON_AddNumberToObject(value.first, "page", value.second.page);
            cJSON_AddNumberToObject(value.first, "slot", value.second.slot);
        }
        cJSON_AddNumberToObject(fields.get(), "count", move.count);
        uint16_t reverseCount = 0;
        if (move.swap) {
            const chest::Address destination = move.destination;
            const chest::Slots& values = destination.page < 0 ? plannedBackpack : plannedPages.at(destination.page).slots;
            reverseCount = values.at(destination.slot).count;
        }
        cJSON_AddNumberToObject(fields.get(), "reverseCount", reverseCount);
    }
    history.record(world, std::move(fields));
}

Json ChestPagerFeature::events(Startup& startup, const cJSON& arguments) {
    return history.read(startup.worlds.revision(), cJSON_GetArrayItem(&arguments, 2)->valuestring,
        cJSON_GetArrayItem(&arguments, 3)->valuestring);
}

}
