#include "InventorySnapshot.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <charconv>
#include <cmath>
#include <limits>
#include <optional>
#include <vector>

namespace infinite {
namespace {

const cJSON* field(const cJSON* object, const char* name) {
    const std::string_view key(name);
    return cJSON_GetObjectItemLength(object, key.data(), key.size());
}

std::optional<int64_t> integer(const cJSON* value) {
    if (cJSON_IsNumber(value)) {
        const std::string_view text(value->valuestring, value->valuestring_length);
        if (text.find_first_of(".eE") == text.npos) {
            int64_t signedNumber = 0;
            const auto signedResult = std::from_chars(text.data(), text.data() + text.size(), signedNumber);
            if (signedResult.ec == std::errc{}) return signedNumber;
            uint64_t unsignedNumber = 0;
            const auto unsignedResult = std::from_chars(text.data(), text.data() + text.size(), unsignedNumber);
            if (unsignedResult.ec == std::errc{}) return {};
        }
        const double number = value->valuedouble;
        if (number >= -0x1p63 && number < 0x1p63) return static_cast<int64_t>(number);
    } else if (cJSON_IsString(value)) {
        const std::string_view text(value->valuestring, value->valuestring_length);
        int64_t result = 0;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
        if (parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size()) return result;
    }
    return {};
}

std::optional<int64_t> integer(const cJSON* object, const char* name) {
    return integer(field(object, name));
}

bool within(std::optional<int64_t> value, int64_t first, int64_t last) {
    return value && *value >= first && *value <= last;
}

bool isReady(const cJSON* ready) {
    if (cJSON_IsTrue(ready)) return true;
    if (!cJSON_IsString(ready)) return false;
    std::string value(ready->valuestring, ready->valuestring_length);
    for (char& byte : value) {
        if (byte >= 'A' && byte <= 'Z') byte += 'a' - 'A';
    }
    return value == "true";
}

struct Snapshot {
    Json data;
    std::array<const cJSON*, 36> slots{};
    int selected;

    static std::optional<Snapshot> read(const char* raw) {
        const std::string_view text(raw);
        if (textLength(text) > 32 * 1024 || !validUtf8(text)) return {};
        Json data(cJSON_ParseExactNumbers(raw, text.size() + 1), cJSON_Delete);
        if (!cJSON_IsObject(data.get()) || !isReady(field(data.get(), "ready"))) return {};
        const std::optional<int64_t> selected = integer(data.get(), "selectedSlot");
        const cJSON* items = field(data.get(), "items");
        if (!within(selected, 0, 8) || !cJSON_IsArray(items) || cJSON_GetArraySize(items) > 36) return {};
        Snapshot result{std::move(data), {}, static_cast<int>(*selected)};
        for (const cJSON* row = items->child; row; row = row->next) {
            if (!cJSON_IsObject(row)) return {};
            const std::optional<int64_t> slot = integer(row, "slot");
            const cJSON* id = field(row, "id");
            if (!within(slot, 0, 35) || !within(integer(row, "count"), 1, 255) ||
                !within(integer(row, "aux"), 0, 65535) || !cJSON_IsString(id) ||
                blank({id->valuestring, id->valuestring_length}) || result.slots[*slot]) return {};
            result.slots[*slot] = row;
        }
        return result;
    }

    bool sameContext(const Snapshot& previous) const {
        const cJSON* world = field(data.get(), "worldId");
        const cJSON* oldWorld = field(previous.data.get(), "worldId");
        if (!cJSON_IsString(world) || !cJSON_IsString(oldWorld)) return false;
        const std::string_view worldId(world->valuestring, world->valuestring_length);
        if (worldId.empty() || worldId != std::string_view(oldWorld->valuestring, oldWorld->valuestring_length)) return false;
        for (const char* key : {"dimension", "generation"}) {
            const cJSON* current = field(data.get(), key);
            const cJSON* old = field(previous.data.get(), key);
            if (!cJSON_IsNumber(current) || !cJSON_IsNumber(old) || integer(current) != integer(old)) return false;
        }
        return true;
    }
};

void add(cJSON& parent, const char* name, cJSON* item) {
    Json owned(item, cJSON_Delete);
    if (!owned) throw std::bad_alloc();
    const bool added = name == nullptr
        ? cJSON_AddItemToArray(&parent, owned.get())
        : cJSON_AddItemToObject(&parent, name, owned.get());
    if (!added) throw std::bad_alloc();
    owned.release();
}

Json array() {
    Json result(cJSON_CreateArray(), cJSON_Delete);
    if (!result) throw std::bad_alloc();
    return result;
}

Json reply(bool ready, const char* error = nullptr) {
    Json result = object();
    add(*result, "ready", cJSON_CreateBool(ready));
    if (error) add(*result, "error", cJSON_CreateString(error));
    return result;
}

cJSON* copyItem(const cJSON* row) {
    if (!row) return cJSON_CreateNull();
    return cJSON_Duplicate(row, true);
}

std::string_view identifier(const cJSON& row) {
    const cJSON* id = field(&row, "id");
    assert(cJSON_IsString(id));
    return {id->valuestring, id->valuestring_length};
}

Json summarize(const Snapshot& snapshot) {
    struct Group {
        std::string id;
        int64_t aux;
        int64_t count = 0;
        std::vector<int> slots;
    };
    std::vector<Group> groups;
    Json empty = array();
    for (int slot = 0; slot < 36; ++slot) {
        const cJSON* item = snapshot.slots[slot];
        if (!item) {
            add(*empty, nullptr, cJSON_CreateNumber(slot));
            continue;
        }
        const int64_t aux = *integer(item, "aux");
        const std::string_view id = identifier(*item);
        auto group = std::find_if(groups.begin(), groups.end(), [&](const Group& row) {
            return row.id == id && row.aux == aux;
        });
        if (group == groups.end()) {
            groups.push_back(Group{std::string(id), aux, 0, {}});
            group = groups.end() - 1;
        }
        group->count += *integer(item, "count");
        group->slots.push_back(slot);
    }
    Json totals = array();
    for (const Group& group : groups) {
        Json row = object();
        Json slots = array();
        for (int slot : group.slots) add(*slots, nullptr, cJSON_CreateNumber(slot));
        add(*row, "id", cJSON_CreateStringLength(group.id.data(), group.id.size()));
        add(*row, "aux", cJSON_CreateNumber(group.aux));
        add(*row, "count", cJSON_CreateNumber(group.count));
        add(*row, "slots", slots.release());
        add(*totals, nullptr, row.release());
    }
    Json result = reply(true);
    add(*result, "selectedSlot", cJSON_CreateNumber(snapshot.selected));
    add(*result, "held", copyItem(snapshot.slots[snapshot.selected]));
    add(*result, "emptySlots", empty.release());
    add(*result, "totals", totals.release());
    return result;
}

Json difference(const Snapshot& previous, const Snapshot& current) {
    if (!current.sameContext(previous)) return reply(false, "inventory_context_changed");
    Json changes = array();
    for (int slot = 0; slot < 36; ++slot) {
        const cJSON* before = previous.slots[slot];
        const cJSON* after = current.slots[slot];
        if (!before && !after) continue;
        if (before && after && identifier(*before) == identifier(*after) &&
            integer(before, "aux") == integer(after, "aux") && integer(before, "count") == integer(after, "count")) continue;
        Json row = object();
        add(*row, "slot", cJSON_CreateNumber(slot));
        add(*row, "before", copyItem(before));
        add(*row, "after", copyItem(after));
        add(*changes, nullptr, row.release());
    }
    Json result = reply(true);
    add(*result, "previousSelectedSlot", cJSON_CreateNumber(previous.selected));
    add(*result, "selectedSlot", cJSON_CreateNumber(current.selected));
    add(*result, "changes", changes.release());
    return result;
}
}

bool InventorySnapshot::validIdentifier(std::string_view id) {
    if (id.empty()) return false;
    const auto separator = id.find(':');
    if (separator != std::string_view::npos && (separator == 0 || separator == id.size() - 1)) return false;
    for (size_t index = 0; index < id.size(); ++index) {
        const auto byte = id[index];
        if ((byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9') || byte == '_' || byte == '.' || byte == '-') continue;
        if (byte == ':' && index == separator) continue;
        if (byte == '/' && (separator == std::string_view::npos || index > separator)) continue;
        return false;
    }
    return true;
}

bool InventorySnapshot::supports(std::string_view operation) {
    return operation == "getInventorySlot" || operation == "getHeldItem" || operation == "findInventoryItems" ||
        operation == "summarizeInventory" || operation == "diffInventory";
}

Json InventorySnapshot::query(std::string_view operation, const cJSON* arguments) {
    if (!supports(operation)) throw Error("unsupported_operation", "未知背包快照操作");
    const cJSON* raw = cJSON_GetArrayItem(arguments, 1);
    if (!cJSON_IsString(raw)) throw Error("invalid_argument", "背包快照必须是 JSON 字符串");
    const std::optional<Snapshot> before = Snapshot::read(raw->valuestring);
    if (operation == "diffInventory") {
        const cJSON* next = cJSON_GetArrayItem(arguments, 2);
        if (!cJSON_IsString(next)) throw Error("invalid_argument", "当前背包快照必须是 JSON 字符串");
        const std::optional<Snapshot> after = Snapshot::read(next->valuestring);
        if (!before || !after) return reply(false, "invalid_snapshot");
        return difference(*before, *after);
    }
    if (!before) return reply(false);
    if (operation == "getInventorySlot") {
        const cJSON* slot = cJSON_GetArrayItem(arguments, 2);
        if (!cJSON_IsNumber(slot) || slot->valuedouble < 0 || slot->valuedouble > 35 ||
            std::floor(slot->valuedouble) != slot->valuedouble) return reply(false);
        Json result = reply(true);
        add(*result, "item", copyItem(before->slots[slot->valueint]));
        return result;
    }
    if (operation == "getHeldItem") {
        Json result = reply(true);
        add(*result, "slot", cJSON_CreateNumber(before->selected));
        add(*result, "item", copyItem(before->slots[before->selected]));
        return result;
    }
    if (operation == "summarizeInventory") return summarize(*before);
    const cJSON* name = cJSON_GetArrayItem(arguments, 2);
    const cJSON* aux = cJSON_GetArrayItem(arguments, 3);
    if (!cJSON_IsString(name) || std::string_view(name->valuestring).size() > 160 ||
        !validIdentifier(name->valuestring) || !cJSON_IsNumber(aux) || aux->valuedouble < -1 ||
        aux->valuedouble > 65535 || std::floor(aux->valuedouble) != aux->valuedouble) return reply(false);
    std::string id = name->valuestring;
    if (id.find(':') == std::string::npos) id = "minecraft:" + id;
    Json matches = array();
    int64_t count = 0;
    for (const cJSON* item : before->slots) {
        if (!item || identifier(*item) != id || (aux->valueint != -1 && integer(item, "aux") != aux->valueint)) continue;
        add(*matches, nullptr, copyItem(item));
        count += *integer(item, "count");
    }
    Json result = reply(true);
    add(*result, "items", matches.release());
    add(*result, "count", cJSON_CreateNumber(count));
    return result;
}

}
