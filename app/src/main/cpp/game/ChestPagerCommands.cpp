#include "ChestPagerFeature.h"
#include "Startup.h"
#include <algorithm>
#include <cassert>
#include <charconv>

namespace infinite::game {
namespace {

constexpr int playerPage = -1;
constexpr size_t snapshotLimit = 8;

uint64_t token(const cJSON& arguments, const char* name) {
    const std::string text = stringField(&arguments, name);
    uint64_t value = 0;
    const std::from_chars_result parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || value == 0)
        throw Error("chest_argument", "箱子会话、快照或任务编号无效");
    return value;
}

uint16_t slotIndex(const cJSON& arguments, const char* name, size_t capacity) {
    const int64_t value = integerField(&arguments, name);
    if (value < 0 || static_cast<uint64_t>(value) >= capacity)
        throw Error("chest_slot", "箱子或背包格序号越界");
    return static_cast<uint16_t>(value);
}

bool sameContents(const chest::Slots& first, const chest::Slots& second) {
    return first.size() == second.size() && std::equal(first.begin(), first.end(), second.begin(),
        [](const chest::Stock& a, const chest::Stock& b) {
            if (a.count == 0 && b.count == 0) return true;
            return chest::sameItem(a, b) && a.count == b.count;
        });
}

}

void ChestPagerFeature::retain() {
    if (!snapshots.empty() && snapshots.back().revision == revision) return;
    if (snapshots.size() == snapshotLimit) snapshots.pop_front();
    Snapshot value{session, revision, {}, backpack};
    for (const Page& page : pages) value.pages.push_back(page.slots);
    snapshots.push_back(std::move(value));
}

const ChestPagerFeature::Snapshot& ChestPagerFeature::observedSnapshot(const cJSON& arguments) const {
    const uint64_t seen = token(arguments, "revision");
    const std::deque<Snapshot>::const_iterator snapshot = std::find_if(snapshots.begin(), snapshots.end(),
        [seen](const Snapshot& value) { return value.revision == seen; });
    if (snapshot == snapshots.end()) throw Error("chest_revision", "箱子快照已失效");
    return *snapshot;
}

void ChestPagerFeature::begin(const chest::Plan& plan) {
    if (!plan.error.empty()) throw Error("chest_plan", plan.error);
    moves.assign(plan.moves.begin(), plan.moves.end());
    plannedPages.clear();
    for (size_t index = 0; index < pages.size(); ++index)
        plannedPages.push_back({static_cast<int>(index), pages[index].slots});
    plannedBackpack = backpack;
    preloading = false;
    ++order;
    acknowledged = 0;
    moved = 0;
    error.clear();
    operationRetired = false;
    outcome = "queued";
    if (moves.empty()) outcome = "complete";
}

void ChestPagerFeature::applied(const chest::Move& move) {
    const auto item = [&](chest::Address address) -> chest::Stock& {
        if (address.page == playerPage) return plannedBackpack.at(address.slot);
        return plannedPages.at(address.page).slots.at(address.slot);
    };
    chest::Stock& source = item(move.source);
    chest::Stock& destination = item(move.destination);
    if (move.swap) {
        std::swap(source, destination);
        return;
    }
    if (destination.count == 0) {
        destination = source;
        destination.count = 0;
    }
    destination.count += move.count;
    source.count -= move.count;
    if (source.count == 0) source = {};
}

bool ChestPagerFeature::matchesPlan() const {
    return sameContents(contents, plannedPages.at(active).slots) && sameContents(backpack, plannedBackpack);
}

Json ChestPagerFeature::slots(const chest::Slots& values) {
    Json result(cJSON_CreateArray(), cJSON_Delete);
    for (const chest::Stock& item : values) {
        if (item.count == 0) {
            cJSON_AddItemToArray(result.get(), cJSON_CreateNull());
            continue;
        }
        Json row = object();
        setString(row.get(), "id", item.id);
        cJSON_AddNumberToObject(row.get(), "count", item.count);
        cJSON_AddNumberToObject(row.get(), "aux", item.aux);
        cJSON_AddNumberToObject(row.get(), "limit", item.limit);
        cJSON_AddItemToArray(result.get(), row.release());
    }
    return result;
}

Json ChestPagerFeature::status(bool available) const {
    Json result = object();
    const bool readable = enabled && session != 0 && !cleanup;
    cJSON_AddBoolToObject(result.get(), "available", available);
    cJSON_AddBoolToObject(result.get(), "enabled", enabled);
    cJSON_AddBoolToObject(result.get(), "ready", readable);
    setString(result.get(), "session", std::to_string(session));
    setString(result.get(), "revision", std::to_string(revision));
    cJSON_AddNumberToObject(result.get(), "page", active);
    cJSON_AddNumberToObject(result.get(), "pageCount", pages.size());
    const size_t readPages = std::count_if(pages.begin(), pages.end(), [](const Page& page) { return page.state == "ready"; });
    cJSON_AddNumberToObject(result.get(), "read", readPages);
    cJSON_AddBoolToObject(result.get(), "busy", pending.has_value() || !moves.empty() || intent.has_value());
    cJSON_AddBoolToObject(result.get(), "preloading", preloading);
    cJSON_AddBoolToObject(result.get(), "discoveryComplete", discoveryComplete);
    cJSON_AddBoolToObject(result.get(), "closing", cleanup);
    setString(result.get(), "error", error);
    return result;
}

Json ChestPagerFeature::page(int index, bool inventoryOnly) const {
    Json result = status(true);
    if (inventoryOnly) cJSON_AddItemToObject(result.get(), "playerSlots", slots(backpack).release());
    else {
        const Page& current = pages.at(index);
        cJSON_AddNumberToObject(result.get(), "index", index);
        cJSON_AddNumberToObject(result.get(), "capacity", current.location.partner ? 54 : 27);
        cJSON_ReplaceItemInObjectCaseSensitive(result.get(), "ready", cJSON_CreateBool(current.state == "ready"));
        setString(result.get(), "state", current.state);
        cJSON_AddItemToObject(result.get(), "slots", slots(current.slots).release());
        cJSON_AddItemToObject(result.get(), "playerSlots", slots(backpack).release());
    }
    return result;
}

Json ChestPagerFeature::result() const {
    Json result = object();
    setString(result.get(), "ticket", std::to_string(order));
    setString(result.get(), "state", outcome);
    cJSON_AddNumberToObject(result.get(), "acknowledged", acknowledged);
    cJSON_AddNumberToObject(result.get(), "moved", moved);
    setString(result.get(), "error", error);
    return result;
}

Json ChestPagerFeature::query(bool available, std::string_view name, const cJSON* arguments, std::string_view caller) const {
    std::lock_guard lock(mutex);
    return read(available, name, arguments, caller);
}

Json ChestPagerFeature::read(bool available, std::string_view name, const cJSON* arguments, std::string_view caller) const {
    if (name == "status") return status(available);
    assert(arguments);
    if (name == "moveStatus") {
        const uint64_t ticket = token(*arguments, "ticket");
        if (ticket == order && caller == operationOwner && !operationRetired) return result();
        const std::map<std::string, Json>::const_iterator found = results.find(std::string(caller));
        if (found == results.end() || token(*found->second, "ticket") != ticket)
            throw Error("chest_ticket", "箱子任务已失效");
        return Json(cJSON_Duplicate(found->second.get(), true), cJSON_Delete);
    }
    if (name == "page" || name == "inventory" || name == "window") {
        if (token(*arguments, "session") != session || session == 0)
            throw Error("chest_session", "箱子会话已失效");
        if (name == "inventory") return page(active, true);
        const char* field = "index";
        if (name == "window") field = "first";
        const int64_t index = integerField(arguments, field);
        if (index < 0 || static_cast<uint64_t>(index) >= pages.size()) throw Error("chest_page", "箱子页面不存在");
        if (name == "page") return page(static_cast<int>(index), false);
    }
    Json response = status(available);
    cJSON* rows = cJSON_AddArrayToObject(response.get(), "pages");
    size_t first = 0, last = pages.size();
    if (name == "window") {
        first = static_cast<size_t>(integerField(arguments, "first"));
        constexpr size_t windowPages = 4;
        last = std::min(pages.size(), first + windowPages);
    }
    for (size_t index = first; index < last; ++index) {
        Json entry = object();
        if (name == "window") entry = page(static_cast<int>(index), false);
        else {
            const Page& current = this->pages[index];
            cJSON_AddNumberToObject(entry.get(), "index", index);
            cJSON_AddNumberToObject(entry.get(), "capacity", current.location.partner ? 54 : 27);
            setString(entry.get(), "state", current.state);
            cJSON* position = cJSON_AddArrayToObject(entry.get(), "position");
            for (int32_t axis : current.location.lead) cJSON_AddItemToArray(position, cJSON_CreateNumber(axis));
        }
        cJSON_AddItemToArray(rows, entry.release());
    }
    if (last < this->pages.size()) cJSON_AddNumberToObject(response.get(), "next", last);
    else cJSON_AddNullToObject(response.get(), "next");
    return response;
}

Json ChestPagerFeature::command(InventoryTransactions& transactions, std::string_view name, const cJSON& arguments, std::string_view caller) {
    std::lock_guard lock(mutex);
    if (name == "cancel") {
        if (!cJSON_GetObjectItemCaseSensitive(&arguments, "ticket")) {
            if (!caller.empty() || token(arguments, "session") != session || session == 0)
                throw Error("chest_session", "箱子会话已失效");
            preloading = false;
            return status(true);
        }
        if (token(arguments, "ticket") != order || caller != operationOwner)
            throw Error("chest_ticket", "箱子任务已失效");
        stop(transactions);
        return result();
    }
    if (name == "close") {
        if (token(arguments, "session") != session) throw Error("chest_session", "箱子会话已失效");
        stop(transactions);
        cleanup = true;
        return status(true);
    }
    if (!enabled || session == 0 || cleanup)
        throw Error("chest_session", "请开启分页箱子并打开箱子");
    if (pending || !moves.empty() || intent) throw Error("chest_busy", "箱子任务仍在执行");
    if (token(arguments, "session") != session) throw Error("chest_session", "箱子会话已失效");
    if (name == "preload") { preloading = true; return status(true); }
    const int64_t index = integerField(&arguments, "page");
    if (index < 0 || static_cast<uint64_t>(index) >= pages.size()) throw Error("chest_page", "箱子页面不存在");
    if (name == "select") { requested = static_cast<int>(index); return status(true); }
    const Page& current = pages[index];
    if (current.state != "ready" || backpack.empty()) throw Error("chest_page_unavailable", "箱子页面尚未同步");
    if (name == "sort" || name == "fetch") {
        const cJSON* all = cJSON_GetObjectItemCaseSensitive(&arguments, "all");
        const cJSON* cross = cJSON_GetObjectItemCaseSensitive(&arguments, "cross");
        if (!cJSON_IsBool(all) || !cJSON_IsBool(cross)) throw Error("chest_argument", "整理范围必须是布尔值");
        Intent next{std::string(name), static_cast<int>(index), cJSON_IsTrue(all) != 0, cJSON_IsTrue(cross) != 0, 0, 0, {}};
        if (name == "fetch") {
            next.slot = slotIndex(arguments, "slot", current.slots.size());
            const Snapshot& snapshot = observedSnapshot(arguments);
            if (static_cast<size_t>(index) >= snapshot.pages.size() || snapshot.pages[index].empty() ||
                snapshot.pages[index][next.slot] != current.slots[next.slot])
                throw Error("chest_revision", "取货来源物品已变化");
            const int64_t count = integerField(&arguments, "count");
            if (count <= 0 || count > UINT32_MAX || current.slots[next.slot].count == 0)
                throw Error("chest_argument", "取出物品或数量无效");
            next.count = static_cast<uint32_t>(count);
            next.item = current.slots[next.slot];
        }
        intent = std::move(next);
        ++order;
        acknowledged = moved = 0;
        outcome = "queued";
        error.clear();
        operationOwner = caller;
        operationRetired = false;
        return result();
    }
    const Snapshot& snapshot = observedSnapshot(arguments);
    int sourcePage = static_cast<int>(index), destinationPage = playerPage;
    if (name == "put") { sourcePage = playerPage; destinationPage = static_cast<int>(index); }
    if (name == "move") {
        const std::string area = stringField(&arguments, "area");
        if (area != "chest" && area != "inventory") throw Error("chest_argument", "箱子搬运区域无效");
        if (area == "inventory") sourcePage = playerPage;
        destinationPage = sourcePage;
    }
    const chest::Slots& sourceSlots = sourcePage == playerPage ? backpack : current.slots;
    const chest::Slots& destinationSlots = destinationPage == playerPage ? backpack : current.slots;
    const uint16_t from = slotIndex(arguments, "from", sourceSlots.size());
    const uint16_t to = slotIndex(arguments, "to", destinationSlots.size());
    if (sourcePage == destinationPage && from == to) throw Error("chest_same_slot", "来源与目标必须是不同格");
    const int64_t quantity = integerField(&arguments, "count");
    const chest::Stock& source = sourceSlots[from];
    const chest::Stock& destination = destinationSlots[to];
    if (quantity <= 0 || quantity > UINT8_MAX) throw Error("chest_argument", "搬运数量必须为 1–255");
    if (quantity > source.count || source.networkId <= 0) throw Error("chest_source", "搬运来源物品已变化");
    if (destination.count && (!chest::sameItem(source, destination) || !source.stackable || !destination.stackable))
        throw Error("chest_destination", "目标格物品无法堆叠");
    if (destination.count && destination.networkId <= 0) throw Error("chest_destination", "目标格物品已变化");
    if (destination.count + quantity > source.limit) throw Error("chest_full", "搬运数量超出目标容量");
    if (static_cast<size_t>(index) >= snapshot.pages.size() || snapshot.pages[index].empty())
        throw Error("chest_revision", "箱子快照已失效");
    const chest::Slots& oldSource = sourcePage == playerPage ? snapshot.backpack : snapshot.pages[index];
    const chest::Slots& oldDestination = destinationPage == playerPage ? snapshot.backpack : snapshot.pages[index];
    if (oldSource[from] != source || oldDestination[to] != destination)
        throw Error("chest_revision", "来源或目标物品已变化");
    chest::Plan plan;
    plan.moves.push_back({{sourcePage, from}, {destinationPage, to}, static_cast<uint16_t>(quantity), false});
    begin(plan);
    operationOwner = caller;
    return result();
}

}
