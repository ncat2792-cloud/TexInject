#include "Materials.h"
#include <tuple>

namespace infinite::building {

Json materials(const Document& document, const BlockMapper& mapper) {
    using Key = std::tuple<std::string, std::string, uint16_t, bool>;
    struct Entry { Document::Block block; size_t count; };
    std::map<Key, Entry> entries;
    document.visit([&](const Document::Block& block) {
        const Key key{block.identifier, block.states, block.aux, block.native};
        const std::map<Key, Entry>::iterator found = entries.find(key);
        if (found == entries.end()) entries.emplace(key, Entry{block, 1});
        else ++found->second.count;
    });
    Json result = object();
    cJSON* rows = cJSON_AddArrayToObject(result.get(), "materials");
    size_t mapped = 0, skipped = 0, unsupported = 0;
    for (const std::pair<const Key, Entry>& item : entries) {
        const Entry& entry = item.second;
        cJSON* row = cJSON_CreateObject();
        cJSON_AddItemToArray(rows, row);
        setString(row, "source", entry.block.identifier);
        setString(row, "states", entry.block.states);
        cJSON_AddNumberToObject(row, "sourceAux", entry.block.aux);
        cJSON_AddNumberToObject(row, "count", entry.count);
        try {
            const BlockMapper::Spec target = mapper.map(entry.block);
            setString(row, "target", target.identifier);
            cJSON_AddNumberToObject(row, "aux", target.aux);
            cJSON_AddNumberToObject(row, "phase", static_cast<unsigned>(target.phase));
            cJSON_AddBoolToObject(row, "stateful", target.stateful);
            setString(row, "warning", target.warning);
            if (target.phase == BlockMapper::Phase::Clear) skipped += entry.count;
            else mapped += entry.count;
        } catch (const Error& error) {
            if (error.code != "building_mapping") throw;
            setString(row, "error", error.what());
            unsupported += entry.count;
        }
    }
    cJSON_AddNumberToObject(result.get(), "mappedBlocks", mapped);
    cJSON_AddNumberToObject(result.get(), "skippedBlocks", skipped);
    cJSON_AddNumberToObject(result.get(), "unsupportedBlocks", unsupported);
    return result;
}

}
