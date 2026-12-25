#include "ChestMemory.h"
#include "Crafting.h"

namespace infinite {
namespace {
using Item = Crafting::Item;
using Locations = std::map<Item, Json>;
constexpr int pageSize = 64;
constexpr int maxLocations = 5;
constexpr int anyAux = -1;

void collectLocations(const cJSON& box, const Crafting& crafting, Locations& wanted) {
    Crafting::Ledger counts;
    const cJSON* items = cJSON_GetObjectItemCaseSensitive(&box, "items");
    for (const cJSON* row = items->child; row; row = row->next) {
        const Item item = crafting.canonical(stringField(row, "id"), integerField(row, "aux"));
        const int64_t count = integerField(row, "count");
        if (wanted.contains(item)) counts[item] += count;
        const Item allVariants{item.id, anyAux};
        if (wanted.contains(allVariants)) counts[allVariants] += count;
    }
    for (const auto& [item, count] : counts) {
        cJSON* list = wanted.at(item).get();
        if (cJSON_GetArraySize(list) == maxLocations) continue;
        Json location = object();
        for (const char* field : {"x", "y", "z", "dimension", "observedAt"})
            cJSON_AddNumberToObject(location.get(), field, integerField(&box, field));
        cJSON_AddNumberToObject(location.get(), "count", count);
        cJSON_AddItemToArray(list, location.release());
    }
}
}

void ChestMemory::locate(cJSON& checklist, const Crafting& crafting) {
    Locations wanted;
    cJSON* materials = cJSON_GetObjectItemCaseSensitive(&checklist, "materials");
    for (const cJSON* row = materials->child; row; row = row->next) {
        if (integerField(row, "missing") == 0) continue;
        const Item item{stringField(row, "id"), static_cast<int>(integerField(row, "aux"))};
        wanted.emplace(item, Json(cJSON_CreateArray(), cJSON_Delete));
    }
    if (wanted.empty()) return;
    const std::string id = stringField(&checklist, "worldId");
    const int dimension = integerField(&checklist, "dimension");
    // Serialize the read with saves so that rows cannot move between pages.
    std::lock_guard writer(storage);
    for (int offset = 0; ; offset += pageSize) {
        const Json page = search(id, "", offset, pageSize);
        const cJSON* entries = cJSON_GetObjectItemCaseSensitive(page.get(), "entries");
        for (const cJSON* box = entries->child; box; box = box->next) {
            if (integerField(box, "dimension") == dimension) collectLocations(*box, crafting, wanted);
        }
        if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(page.get(), "hasMore"))) break;
    }
    for (cJSON* row = materials->child; row; row = row->next) {
        if (integerField(row, "missing") == 0) continue;
        const Item item{stringField(row, "id"), static_cast<int>(integerField(row, "aux"))};
        cJSON_AddItemToObject(row, "locations", wanted.at(item).release());
    }
}

}
