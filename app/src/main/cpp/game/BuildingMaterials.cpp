#include "BuildingFeature.h"
#include "Startup.h"
#include "services/DisplayNames.h"
#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <vector>

namespace infinite::game {
namespace {

std::string cleanLookupId(std::string_view raw) {
    const size_t bracket = raw.find('[');
    if (bracket != std::string_view::npos) raw = raw.substr(0, bracket);
    std::string out(raw);
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (out.find(':') == std::string::npos && !out.empty()) out.insert(0, "minecraft:");
    return out;
}

std::string resolveMaterialDisplayName(const DisplayNames* names, const std::string& canonicalKey,
    const std::string& bedrockId, uint16_t bedrockAux, const std::string& sourceId, uint16_t sourceAux) {
    if (names != nullptr) {
        const std::string canonicalFull = "minecraft:" + canonicalKey;
        std::string found = names->item(canonicalFull, 0);
        if (!found.empty()) return found;
        found = names->block(canonicalFull, 0);
        if (!found.empty()) return found;
        const std::string cleanBedrock = cleanLookupId(bedrockId);
        if (!cleanBedrock.empty()) {
            found = names->block(cleanBedrock, bedrockAux);
            if (!found.empty()) return found;
            found = names->item(cleanBedrock, bedrockAux);
            if (!found.empty()) return found;
        }
        const std::string cleanSource = cleanLookupId(sourceId);
        if (!cleanSource.empty()) {
            found = names->block(cleanSource, sourceAux);
            if (!found.empty()) return found;
            found = names->item(cleanSource, sourceAux);
            if (!found.empty()) return found;
        }
    }
    return canonicalKey;
}

void accumulateInventoryItem(const cJSON* item, std::unordered_map<std::string, uint64_t>& owned) {
    if (!cJSON_IsObject(item)) return;
    const cJSON* idField = cJSON_GetObjectItemCaseSensitive(item, "id");
    const cJSON* countField = cJSON_GetObjectItemCaseSensitive(item, "count");
    if (!cJSON_IsString(idField) || !cJSON_IsNumber(countField) || countField->valueint <= 0) return;
    const cJSON* auxField = cJSON_GetObjectItemCaseSensitive(item, "aux");
    const uint16_t aux = cJSON_IsNumber(auxField) && auxField->valueint >= 0
        ? static_cast<uint16_t>(auxField->valueint) : 0;
    const building::MaterialRequirement req = building::projectionMaterialKey(idField->valuestring, aux);
    if (!req.key.empty()) owned[req.key] += static_cast<uint64_t>(countField->valueint);
}

struct AggregatedMaterial {
    std::string key;
    std::string displayName;
    std::string source;
    std::string target;
    uint16_t aux = 0;
    uint64_t total = 0;
    uint64_t placed = 0;
    uint64_t owned = 0;
    uint64_t remaining = 0;
    uint64_t missing = 0;
    bool enough = false;
};

} // namespace

bool BuildingFeature::readPlayerInventoryCounts(Startup& startup, std::unordered_map<std::string, uint64_t>& owned) {
    if (!startup.visibleWorld || !startup.clients.ready() || !startup.inventoryReader.ready()) return false;
    try {
        const Json snapshot = startup.update.read([&startup](void* game) {
            if (!startup.visibleWorld) throw Error("inventory_unavailable", "游戏已暂停");
            void* client = startup.clients.primary(game);
            void* player = client ? startup.clients.player(client) : nullptr;
            if (!player) throw Error("inventory_unavailable", "玩家不可用");
            return startup.inventoryReader.capture(player);
        }, std::chrono::milliseconds{250});
        const cJSON* items = cJSON_GetObjectItemCaseSensitive(snapshot.get(), "items");
        if (cJSON_IsArray(items)) {
            for (const cJSON* row = items->child; row != nullptr; row = row->next)
                accumulateInventoryItem(row, owned);
        }
        accumulateInventoryItem(cJSON_GetObjectItemCaseSensitive(snapshot.get(), "offhand"), owned);
        return true;
    } catch (const Error& failure) {
        if (failure.code != "inventory_unavailable" && failure.code != "inventory_wire" &&
            failure.code != "update_timeout" && failure.code != "player_unavailable") throw;
        return false;
    }
}

Json BuildingFeature::materials(Startup& startup, const LoadNames& loadNames) const {
    std::shared_ptr<const building::ChunkedBlueprint> sourceBp;
    std::shared_ptr<building::ChunkedProjection> sourceProj;
    bool activeProjection = false;
    {
        std::lock_guard lock(mutex);
        sourceBp = blueprint;
        sourceProj = projection;
        activeProjection = projecting;
    }

    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", sourceBp != nullptr);
    cJSON_AddBoolToObject(result.get(), "projecting", activeProjection);
    cJSON_AddNumberToObject(result.get(), "mappedBlocks", sourceBp ? static_cast<double>(sourceBp->mappedBlocks()) : 0.0);
    cJSON_AddNumberToObject(result.get(), "skippedBlocks", sourceBp ? static_cast<double>(sourceBp->skippedBlocks()) : 0.0);
    cJSON_AddNumberToObject(result.get(), "unsupportedBlocks", sourceBp ? static_cast<double>(sourceBp->unsupportedBlocks()) : 0.0);

    if (sourceBp == nullptr) {
        cJSON_AddBoolToObject(result.get(), "inventoryAvailable", false);
        cJSON_AddNumberToObject(result.get(), "totalTypes", 0);
        cJSON_AddNumberToObject(result.get(), "totalRequired", 0);
        cJSON_AddNumberToObject(result.get(), "totalPlaced", 0);
        cJSON_AddNumberToObject(result.get(), "totalRemaining", 0);
        cJSON_AddNumberToObject(result.get(), "totalMissing", 0);
        cJSON_AddArrayToObject(result.get(), "materials");
        return result;
    }

    std::shared_ptr<const DisplayNames> names = loadNames ? loadNames() : nullptr;
    std::unordered_map<std::string, uint64_t> ownedCounts;
    const bool inventoryAvailable = readPlayerInventoryCounts(startup, ownedCounts);
    cJSON_AddBoolToObject(result.get(), "inventoryAvailable", inventoryAvailable);

    const std::vector<uint64_t> placedByPalette = (activeProjection && sourceProj != nullptr)
        ? sourceProj->palettePlacedCounts() : std::vector<uint64_t>{};

    std::unordered_map<std::string, size_t> indexByKey;
    std::vector<AggregatedMaterial> aggregated;
    const auto& palette = sourceBp->palette();
    for (size_t i = 0; i < palette.size(); ++i) {
        const building::ChunkedBlueprint::PaletteEntry& pe = palette[i];
        if (pe.count == 0) continue;
        const std::string& effectiveId = pe.bedrockId.empty() ? pe.identifier : pe.bedrockId;
        const uint16_t effectiveAux = pe.bedrockId.empty() ? pe.aux : pe.bedrockAux;
        const building::MaterialRequirement req = building::projectionMaterialKey(effectiveId, effectiveAux);
        if (req.key.empty() || building::isProjectionAir(req.key)) continue;

        auto [it, inserted] = indexByKey.emplace(req.key, aggregated.size());
        if (inserted) {
            AggregatedMaterial entry;
            entry.key = req.key;
            entry.displayName = resolveMaterialDisplayName(
                names.get(), req.key, effectiveId, effectiveAux, pe.identifier, pe.aux);
            entry.source = pe.identifier;
            entry.target = effectiveId;
            entry.aux = effectiveAux;
            aggregated.push_back(std::move(entry));
        }
        AggregatedMaterial& row = aggregated[it->second];
        row.total += pe.count * req.itemMultiplier;
        const uint64_t placed = i < placedByPalette.size() ? placedByPalette[i] : 0ULL;
        row.placed += placed * req.itemMultiplier;
    }

    uint64_t totalRequired = 0, totalPlaced = 0, totalRemaining = 0, totalMissing = 0;
    for (AggregatedMaterial& row : aggregated) {
        row.remaining = row.total > row.placed ? (row.total - row.placed) : 0;
        if (inventoryAvailable) {
            const auto found = ownedCounts.find(row.key);
            row.owned = found != ownedCounts.end() ? found->second : 0;
            row.missing = row.remaining > row.owned ? (row.remaining - row.owned) : 0;
            row.enough = row.owned >= row.remaining;
        } else {
            row.owned = 0;
            row.missing = row.remaining;
            row.enough = false;
        }
        totalRequired += row.total;
        totalPlaced += row.placed;
        totalRemaining += row.remaining;
        totalMissing += row.missing;
    }

    std::sort(aggregated.begin(), aggregated.end(), [inventoryAvailable](const AggregatedMaterial& a, const AggregatedMaterial& b) {
        if (inventoryAvailable && a.missing != b.missing) return a.missing > b.missing;
        if (a.remaining != b.remaining) return a.remaining > b.remaining;
        if (a.total != b.total) return a.total > b.total;
        return a.key < b.key;
    });

    cJSON_AddNumberToObject(result.get(), "totalTypes", static_cast<double>(aggregated.size()));
    cJSON_AddNumberToObject(result.get(), "totalRequired", static_cast<double>(totalRequired));
    cJSON_AddNumberToObject(result.get(), "totalPlaced", static_cast<double>(totalPlaced));
    cJSON_AddNumberToObject(result.get(), "totalRemaining", static_cast<double>(totalRemaining));
    cJSON_AddNumberToObject(result.get(), "totalMissing", static_cast<double>(totalMissing));

    cJSON* rows = cJSON_AddArrayToObject(result.get(), "materials");
    for (const AggregatedMaterial& entry : aggregated) {
        cJSON* row = cJSON_CreateObject();
        setString(row, "key", entry.key);
        setString(row, "displayName", entry.displayName);
        setString(row, "source", entry.source);
        setString(row, "target", entry.target);
        cJSON_AddNumberToObject(row, "aux", entry.aux);
        cJSON_AddNumberToObject(row, "count", static_cast<double>(entry.total));
        cJSON_AddNumberToObject(row, "total", static_cast<double>(entry.total));
        cJSON_AddNumberToObject(row, "placed", static_cast<double>(entry.placed));
        cJSON_AddNumberToObject(row, "remaining", static_cast<double>(entry.remaining));
        cJSON_AddNumberToObject(row, "owned", inventoryAvailable ? static_cast<double>(entry.owned) : -1.0);
        cJSON_AddNumberToObject(row, "missing", static_cast<double>(entry.missing));
        cJSON_AddBoolToObject(row, "enough", entry.enough);
        cJSON_AddItemToArray(rows, row);
    }
    return result;
}

}
