#include "ChestPagerFeature.h"
#include "services/DisplayNames.h"
#include <algorithm>
#include <map>

namespace infinite::game {
namespace {
constexpr size_t resultLimit = 24;
std::string lowerAscii(std::string text) {
    for (char& letter : text) {
        if (letter >= 'A' && letter <= 'Z') letter += 'a' - 'A';
    }
    return text;
}
struct Source { size_t page, slot; uint16_t count; };
struct Match {
    std::string id, name;
    uint16_t aux;
    uint64_t total = 0;
    std::vector<Source> sources;
};
}

Json ChestPagerFeature::search(const cJSON& arguments, const DisplayNames& names) const {
    const std::string expected = stringField(&arguments, "session");
    const std::string query = lowerAscii(stringField(&arguments, "query"));
    const int64_t offset = integerField(&arguments, "offset");
    if (offset < 0) throw Error("chest_argument", "搜索偏移必须是非负整数");
    std::lock_guard lock(mutex);
    if (session == 0 || expected != std::to_string(session) || cleanup)
        throw Error("chest_session", "箱子会话已失效");
    std::vector<Match> matches;
    std::map<std::string, size_t> grouped;
    std::map<std::pair<std::string, uint16_t>, std::string> labels;
    for (size_t page = 0; page < pages.size(); ++page) {
        if (pages[page].state != "ready") continue;
        const chest::Slots& slots = pages[page].slots;
        for (size_t slot = 0; slot < slots.size(); ++slot) {
            const chest::Stock& item = slots[slot];
            if (item.count == 0) continue;
            const std::pair<std::string, uint16_t> key{item.id, item.aux};
            std::map<std::pair<std::string, uint16_t>, std::string>::iterator label = labels.find(key);
            if (label == labels.end()) label = labels.emplace(key, names.item(item.id, item.aux)).first;
            if (lowerAscii(item.id).find(query) == std::string::npos &&
                lowerAscii(label->second).find(query) == std::string::npos) continue;
            size_t index = matches.size();
            if (item.stackable) index = grouped.emplace(item.identity, index).first->second;
            if (index == matches.size()) matches.push_back({item.id, label->second, item.aux, 0, {}});
            matches[index].total += item.count;
            matches[index].sources.push_back({page, slot, item.count});
        }
    }
    Json response = status(true);
    cJSON_AddNumberToObject(response.get(), "total", matches.size());
    cJSON_AddNumberToObject(response.get(), "offset", offset);
    cJSON* rows = cJSON_AddArrayToObject(response.get(), "groups");
    const size_t first = static_cast<size_t>(offset);
    const size_t end = std::min(matches.size(), first + resultLimit);
    for (size_t index = first; index < end; ++index) {
        const Match& match = matches[index];
        cJSON* row = cJSON_CreateObject();
        cJSON_AddItemToArray(rows, row);
        setString(row, "id", match.id);
        setString(row, "name", match.name);
        cJSON_AddNumberToObject(row, "aux", match.aux);
        cJSON_AddNumberToObject(row, "count", match.total);
        cJSON* sources = cJSON_AddArrayToObject(row, "sources");
        for (const Source& source : match.sources) {
            cJSON* entry = cJSON_CreateObject();
            cJSON_AddItemToArray(sources, entry);
            cJSON_AddNumberToObject(entry, "page", source.page);
            cJSON_AddNumberToObject(entry, "slot", source.slot);
            cJSON_AddNumberToObject(entry, "count", source.count);
        }
    }
    if (end < matches.size()) cJSON_AddNumberToObject(response.get(), "next", end);
    else cJSON_AddNullToObject(response.get(), "next");
    return response;
}

}
