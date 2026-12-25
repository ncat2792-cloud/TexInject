#include "EventHistory.h"
#include <cassert>
#include <charconv>

namespace infinite {
namespace {
constexpr size_t historyLimit = 32;
}

void EventHistory::resetWorld(uint64_t value) {
    if (world == value) return;
    world = value;
    sequence = 0;
    rows.clear();
}

void EventHistory::record(uint64_t revision, Json fields) {
    assert(cJSON_IsObject(fields.get()));
    std::lock_guard lock(mutex);
    resetWorld(revision);
    ++sequence;
    setString(fields.get(), "sequence", std::to_string(sequence));
    if (rows.size() == historyLimit) rows.pop_front();
    rows.push_back(std::move(fields));
}

Json EventHistory::read(uint64_t currentWorld, std::string_view expectedWorld, std::string_view cursor) {
    uint64_t after = 0;
    if (!cursor.empty()) {
        const char* end = cursor.data() + cursor.size();
        const std::from_chars_result result = std::from_chars(cursor.data(), end, after);
        if (result.ec != std::errc{} || result.ptr != end) throw Error("script_argument", "事件序号无效");
    }
    Json result = object();
    const std::string revision = std::to_string(currentWorld);
    setString(result.get(), "worldRevision", revision);
    if (revision != expectedWorld) return result;
    std::lock_guard lock(mutex);
    resetWorld(currentWorld);
    if (cursor.empty()) after = sequence;
    if (after > sequence) throw Error("script_argument", "事件序号超前");
    const uint64_t oldest = sequence - rows.size();
    uint64_t dropped = 0;
    if (after < oldest) {
        dropped = oldest - after;
        after = oldest;
    }
    setString(result.get(), "sequence", std::to_string(sequence));
    cJSON_AddNumberToObject(result.get(), "dropped", static_cast<double>(dropped));
    cJSON* output = cJSON_AddArrayToObject(result.get(), "events");
    for (uint64_t index = after; index < sequence; ++index)
        cJSON_AddItemToArray(output, cJSON_Duplicate(rows[index - oldest].get(), true));
    return result;
}

}
