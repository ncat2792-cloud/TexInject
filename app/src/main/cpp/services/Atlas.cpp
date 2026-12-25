#include "Atlas.h"
#include "AtlasRaster.h"
#include <algorithm>
#include <cmath>

namespace infinite::atlas {
namespace {
constexpr uint64_t saveEvery = 75;
constexpr int32_t maximumReach = 64;
constexpr int32_t minimumReach = 6;
constexpr std::chrono::milliseconds mountLifetime{500};

Point cellAt(double x, double z) {
    return {static_cast<int32_t>(std::floor(x / cellWidth)), static_cast<int32_t>(std::floor(z / cellWidth))};
}

constexpr double detailRange = 64;
constexpr double detailRetention = 80;
constexpr double freshRange = 20;

double distanceTo(const Survey& survey, Point cell) {
    const double dx = cell.x * cellWidth + cellWidth / 2 - survey.x;
    const double dz = cell.z * cellWidth + cellWidth / 2 - survey.z;
    return std::hypot(dx, dz);
}

void updateCell(Layer& layer, const Observation& obs, const Survey& survey) {
    const Point key = obs.cell;
    const double distance = distanceTo(survey, key);
    Tile value = obs.tile;
    value.seen = layer.ticks;
    const auto prior = layer.tiles.find(key);
    if (prior == layer.tiles.end()) {
        if (layer.order.size() == cellLimit) {
            layer.tiles.erase(layer.order.front());
            layer.order.pop_front();
        }
        layer.order.push_back(key);
    } else if (distance > freshRange) {
        const uint64_t seen = prior->second.seen;
        const double t = std::max(0.0, detailRange - distance) / (detailRange - freshRange);
        const double blend = t * t * (3 - 2 * t);
        value.seen = seen + static_cast<uint64_t>((layer.ticks - seen) * blend);
    }
    if (survey.layer == endIslands) value.flags |= Resurveyed;
    layer.tiles.insert_or_assign(key, value);
    if (!obs.detail) return;
    if (!layer.details.contains(key)) {
        if (distance > detailRetention) return;
        if (layer.detailOrder.size() == detailLimit) {
            layer.details.erase(layer.detailOrder.front());
            layer.detailOrder.pop_front();
        }
        layer.detailOrder.push_back(key);
    }
    layer.details.insert_or_assign(key, *obs.detail);
}

void step(Layer& layer, const Survey& survey) {
    const Point key{static_cast<int32_t>(std::floor(survey.x)), static_cast<int32_t>(std::floor(survey.z))};
    if (!layer.steps.contains(key)) {
        if (layer.walk.size() == cellLimit) {
            layer.steps.erase(layer.walk.front());
            layer.walk.pop_front();
        }
        layer.walk.push_back(key);
    }
    layer.steps.insert_or_assign(key, *survey.footprint);
    const auto tile = layer.tiles.find(cellAt(survey.x, survey.z));
    if (tile != layer.tiles.end()) tile->second.seen = layer.ticks;
}

void addNotes(cJSON& result, const Notes& notes) {
    cJSON* markers = cJSON_AddArrayToObject(&result, "markers");
    for (const Marker& marker : notes.markers) {
        Json item = object();
        setString(item.get(), "id", marker.id);
        setString(item.get(), "name", marker.name);
        setString(item.get(), "icon", marker.icon);
        cJSON_AddNumberToObject(item.get(), "version", marker.version);
        cJSON_AddNumberToObject(item.get(), "x", marker.x);
        cJSON_AddNumberToObject(item.get(), "y", marker.y);
        cJSON_AddNumberToObject(item.get(), "z", marker.z);
        cJSON_AddNumberToObject(item.get(), "layer", marker.layer);
        cJSON_AddItemToArray(markers, item.release());
    }
}

void addDetails(cJSON& details, const Layer& layer, Point cell, const Survey& survey) {
    constexpr double blendWidth = 16;
    const double distance = distanceTo(survey, cell);
    if (distance >= detailRange) return;
    const auto entry = layer.details.find(cell);
    if (entry == layer.details.end()) return;
    const double weight = std::min(1.0, (detailRange - distance) / blendWidth);
    cJSON_AddItemToArray(&details, cJSON_CreateNumber(cell.x));
    cJSON_AddItemToArray(&details, cJSON_CreateNumber(cell.z));
    cJSON_AddItemToArray(&details, cJSON_CreateNumber(weight));
    for (const Detail& part : entry->second) {
        cJSON_AddItemToArray(&details, cJSON_CreateNumber(part.y));
        cJSON_AddItemToArray(&details, cJSON_CreateNumber(static_cast<int>(part.material)));
    }
}

void drawCells(cJSON& result, const Layer& layer, Point center, int reach, int32_t id, const Survey& survey) {
    cJSON* cells = cJSON_AddArrayToObject(&result, "cells");
    cJSON* details = cJSON_AddArrayToObject(&result, "details");
    const int minZ = center.z - reach;
    const int maxZ = center.z + reach;
    for (int x = center.x - reach; x <= center.x + reach; ++x) {
        std::map<Point, Tile>::const_iterator it = layer.tiles.lower_bound({x, minZ});
        while (it != layer.tiles.end() && it->first.x == x && it->first.z <= maxZ) {
            const Point key = it->first;
            const Tile& tile = it->second;
            ++it;
            if (tile.material == Terrain::Unknown) continue;
            const bool oldEndCap = id == endIslands && !(tile.flags & Resurveyed) &&
                tile.material == Terrain::Rock && tile.y == survey.maxY;
            if (oldEndCap) continue;
            const uint32_t flags = tile.flags & ~Resurveyed;
            cJSON_AddItemToArray(cells, cJSON_CreateNumber(x));
            cJSON_AddItemToArray(cells, cJSON_CreateNumber(key.z));
            cJSON_AddItemToArray(cells, cJSON_CreateNumber(tile.y));
            cJSON_AddItemToArray(cells, cJSON_CreateNumber(static_cast<int>(tile.material)));
            cJSON_AddItemToArray(cells, cJSON_CreateNumber(flags));
            cJSON_AddItemToArray(cells, cJSON_CreateNumber(layer.ticks - tile.seen));
            addDetails(*details, layer, key, survey);
        }
    }
    cJSON* footprints = cJSON_AddArrayToObject(&result, "steps");
    const int left = (center.x - reach) * cellWidth;
    const int right = (center.x + reach + 1) * cellWidth;
    const int top = minZ * cellWidth;
    const int bottom = (maxZ + 1) * cellWidth;
    for (int x = left; x < right; ++x) {
        std::map<Point, int32_t>::const_iterator it = layer.steps.lower_bound({x, top});
        while (it != layer.steps.end() && it->first.x == x && it->first.z < bottom) {
            cJSON_AddItemToArray(footprints, cJSON_CreateNumber(x));
            cJSON_AddItemToArray(footprints, cJSON_CreateNumber(it->first.z));
            ++it;
        }
    }
}

}

const char* mountName(const cJSON& observation) {
    const std::string state = stringField(&observation, "state");
    if (state == "notRiding") return "none";
    if (state == "unknown") return "unknown";
    const cJSON* mount = cJSON_GetObjectItemCaseSensitive(&observation, "mount");
    const cJSON* id = cJSON_GetObjectItemCaseSensitive(mount, "identifier");
    if (cJSON_IsNull(id)) return "unknown";
    const std::string_view name(id->valuestring);
    constexpr std::string_view prefix = "minecraft:";
    if (!name.starts_with(prefix)) return "other";
    const std::string_view type = name.substr(prefix.size());
    if (type == "boat") return "boat";
    if (type == "chest_boat") return "chest_boat";
    if (type == "raft" || type == "bamboo_raft") return "raft";
    if (type == "chest_raft" || type == "bamboo_chest_raft") return "chest_raft";
    if (type == "camel") return "camel";
    constexpr std::string_view cartSuffix = "_minecart";
    if (type == "minecart" || (type.size() > cartSuffix.size() && type.ends_with(cartSuffix))) return "minecart";
    if (type == "horse" || type == "donkey" || type == "mule" || type == "skeleton_horse" ||
        type == "zombie_horse" || type == "llama" || type == "trader_llama") return "horse";
    return "other";
}

Journal::Journal(std::filesystem::path root) : root(std::move(root)) {}

Json Journal::icons() const {
    return iconLibrary(root / "marker_icons.mat");
}

Json Journal::addIcon(const cJSON& input) {
    return saveIcon(root / "marker_icons.mat", input);
}

void Journal::enable(bool value) {
    if (enabled == value) return;
    enabled = value;
    if (!value) leave();
    else syncMarkerCache();
}

void Journal::leave() {
    flush();
    history.clear();
    notes = {};
    clues.clear();
    clueProblem.clear();
    scenery = {};
    current = {};
    syncMarkerCache();
}

void Journal::flush() {
    if (savedRevision == revision) return;
    writeHistory(terrainFile, history);
    savedRevision = revision;
}

void Journal::enter(const Survey& survey) {
    leave();
    const std::string dimension = std::to_string(survey.dimension);
    const std::filesystem::path terrain = root / survey.world / ("terrain-" + dimension + ".mat.gz");
    const std::filesystem::path marks = root / ("markers_" + survey.world + "_" + dimension + ".mat");
    const std::filesystem::path objectives = terrain.parent_path() / "map-clues.mat";
    terrainFile = terrain;
    notesFile = marks;
    cluesFile = objectives;
    history = readHistory(terrainFile);
    notes = readNotes(notesFile, survey.dimension);
    clues = readClues(cluesFile);
}

void Journal::mergeClues(const Findings& findings) {
    if (!findings.problem.empty()) clueProblem = findings.problem;
    if (findings.clues.empty()) return;
    std::vector<Clue> next = clues;
    for (const Clue& clue : findings.clues) {
        if (std::find(next.begin(), next.end(), clue) != next.end()) continue;
        if (next.size() == clueLimit) {
            clueProblem = "本世界已达 512 条地图线索";
            break;
        }
        next.push_back(clue);
    }
    if (next.size() == clues.size()) return;
    writeClues(cluesFile, next);
    clues = std::move(next);
}

void Journal::observe(Survey survey) {
    if (!enabled) throw Error("atlas_disabled", "探险图志已关闭");
    const bool newScope = survey.session != current.session || survey.world != current.world ||
        survey.dimension != current.dimension;
    if (newScope) enter(survey);
    else if (survey.layer != current.layer) flush();
    if (history.size() == layerLimit && !history.contains(survey.layer))
        throw Error("atlas_layers_full", "图志层数已达上限");
    mergeClues(survey.findings);
    Layer& layer = history[survey.layer];
    if (!newScope && survey.layer == current.layer)
        layer.ticks += survey.tick - current.tick;
    else ++layer.ticks;
    for (const Observation& obs : survey.cells) updateCell(layer, obs, survey);
    if (survey.footprint) step(layer, survey);
    if (newScope || survey.layer != current.layer || survey.viewing != current.viewing) scenery = {};
    if (survey.viewing) scenery.observe(survey, std::chrono::steady_clock::now());
    current = std::move(survey);
    ++revision;
    if (revision - savedRevision >= saveEvery) flush();
    syncMarkerCache();
}

SurveyPlan Journal::plan() const {
    if (!enabled) throw Error("atlas_disabled", "探险图志已关闭");
    return {current.session, current.layer, current.cursor, current.center};
}

bool Journal::editable(int32_t layer) const {
    return layer == current.layer && (current.dimension != 0 || layer == surface);
}

void Journal::edit(const std::string& action, const cJSON& input, uint64_t session) {
    if (!enabled || current.world.empty() || current.session != session || integerField(&input, "worldSession") != static_cast<int64_t>(session))
        throw Error("world_changed", "当前图志已切换");
    if (!editable(current.layer)) throw Error("atlas_read_only", "主世界洞层仅可查看地点坐标");
    Notes next = notes;
    editNote(next, action, input, current.dimension, current.layer);
    writeNotes(notesFile, next);
    notes = std::move(next);
    syncMarkerCache();
}

Json Journal::status(uint64_t session) const {
    Json result = object();
    cJSON* out = result.get();
    cJSON_AddBoolToObject(out, "enabled", enabled);
    const bool ready = enabled && !current.world.empty() && current.session == session;
    cJSON_AddBoolToObject(out, "ready", ready);
    if (!ready) {
        if (enabled) setString(out, "reason", "等待玩家进入存档");
        else setString(out, "reason", "探险图志已关闭");
        return result;
    }
    setString(out, "reason", "");
    setString(out, "world", current.world);
    cJSON_AddNumberToObject(out, "dim", current.dimension);
    cJSON_AddNumberToObject(out, "worldSession", current.session);
    cJSON_AddNumberToObject(out, "layer", current.layer);
    cJSON_AddNumberToObject(out, "x", current.x);
    cJSON_AddNumberToObject(out, "y", current.y);
    cJSON_AddNumberToObject(out, "z", current.z);
    cJSON_AddNumberToObject(out, "yaw", current.yaw);
    cJSON_AddNumberToObject(out, "minY", current.minY);
    cJSON_AddNumberToObject(out, "maxY", current.maxY);
    const Layer& active = history.at(current.layer);
    cJSON_AddNumberToObject(out, "ticks", active.ticks);
    cJSON_AddNumberToObject(out, "explored", active.tiles.size());
    cJSON_AddNumberToObject(out, "walked", active.steps.size());
    const Scenery::Time now = std::chrono::steady_clock::now();
    if (current.viewing) {
        const bool expired = now >= current.sampledAt + mountLifetime;
        setString(out, "mount", expired ? "unknown" : current.mount);
    }
    setString(out, "scenery", scenery.line(now));
    if (!clueProblem.empty()) setString(out, "cluesReason", clueProblem);
    cJSON* entries = cJSON_AddArrayToObject(out, "clues");
    for (const Clue& clue : clues) {
        if (clue.dimension != current.dimension) continue;
        Json item = object();
        cJSON_AddNumberToObject(item.get(), "x", clue.x);
        cJSON_AddNumberToObject(item.get(), "z", clue.z);
        cJSON_AddNumberToObject(item.get(), "dim", clue.dimension);
        cJSON_AddNumberToObject(item.get(), "radius", clue.radius);
        setString(item.get(), "name", clueName(clue.kind));
        cJSON_AddItemToArray(entries, item.release());
    }
    cJSON_AddNumberToObject(out, "revision", revision);
    if (current.night) cJSON_AddBoolToObject(out, "night", *current.night);
    if (current.hudVisible) cJSON_AddBoolToObject(out, "hudVisible", *current.hudVisible);
    cJSON* layers = cJSON_AddArrayToObject(out, "layers");
    for (const std::pair<const int32_t, Layer>& entry : history)
        cJSON_AddItemToArray(layers, cJSON_CreateNumber(entry.first));
    return result;
}

Json Journal::page(const cJSON& request, uint64_t session) const {
    Json result = status(session);
    if (!enabled || current.world.empty() || current.session != session) return result;
    const int64_t reach = integerField(&request, "reach");
    if (reach < minimumReach || reach > maximumReach) throw Error("atlas_view", "图志范围无效");
    Point center = cellAt(current.x, current.z);
    int32_t layer = current.layer;
    if (cJSON_HasObjectItem(&request, "worldSession") && integerField(&request, "worldSession") == static_cast<int64_t>(session)) {
        const int64_t x = integerField(&request, "centerX");
        const int64_t z = integerField(&request, "centerZ");
        if (x < -worldLimit || x > worldLimit || z < -worldLimit || z > worldLimit)
            throw Error("atlas_view", "图志坐标无效");
        center = cellAt(x, z);
        const int64_t id = integerField(&request, "layer");
        if (id < INT32_MIN || id > INT32_MAX || !history.contains(id)) throw Error("atlas_view", "图志层不存在");
        layer = static_cast<int32_t>(id);
    }
    cJSON_AddNumberToObject(result.get(), "pageLayer", layer);
    cJSON_AddBoolToObject(result.get(), "editable", editable(layer));
    cJSON_AddNumberToObject(result.get(), "centerX", center.x);
    cJSON_AddNumberToObject(result.get(), "centerZ", center.z);
    cJSON_AddNumberToObject(result.get(), "reach", reach);
    const Layer& selected = history.at(layer);
    cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(result.get(), "explored"), selected.tiles.size());
    cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(result.get(), "walked"), selected.steps.size());
    addNotes(*result, notes);
    drawCells(*result, selected, center, static_cast<int>(reach), layer, current);
    return result;
}

namespace {

double numberField(const cJSON* object, const char* name) {
    const cJSON* field = cJSON_GetObjectItemCaseSensitive(object, name);
    if (!cJSON_IsNumber(field) || !std::isfinite(field->valuedouble))
        throw Error("atlas_view", "图志数值参数无效");
    return field->valuedouble;
}

bool optionalBool(const cJSON* object, const char* name, bool fallback) {
    const cJSON* field = cJSON_GetObjectItemCaseSensitive(object, name);
    if (!field) return fallback;
    if (!cJSON_IsBool(field)) throw Error("atlas_view", "图志开关参数无效");
    return cJSON_IsTrue(field);
}

RasterMode parseMode(const std::string& mode) {
    if (mode == "RELIEF") return RasterMode::Relief;
    if (mode == "FLAT") return RasterMode::Flat;
    if (mode == "PLAN") return RasterMode::Plan;
    throw Error("atlas_view", "图志视图模式无效");
}

std::optional<int32_t> exactHeightAt(const Layer& layer, int32_t blockX, int32_t blockZ) {
    const int32_t cx = static_cast<int32_t>(std::floor(static_cast<double>(blockX) / cellWidth));
    const int32_t cz = static_cast<int32_t>(std::floor(static_cast<double>(blockZ) / cellWidth));
    const auto it = layer.tiles.find({cx, cz});
    if (it == layer.tiles.end() || it->second.material == Terrain::Unknown) return std::nullopt;
    const auto detail = layer.details.find({cx, cz});
    if (detail != layer.details.end()) {
        const int lx = blockX - cx * cellWidth;
        const int lz = blockZ - cz * cellWidth;
        const int part = (lz / 2) * 2 + (lx / 2);
        if (detail->second[static_cast<size_t>(part)].material != Terrain::Unknown)
            return detail->second[static_cast<size_t>(part)].y;
    }
    return it->second.y;
}

}

Json Journal::renderRaster(const cJSON& request, uint64_t session, std::string& rgbaOut) const {
    rgbaOut.clear();
    Json result = status(session);
    if (!enabled || current.world.empty() || current.session != session) return result;
    const int64_t width = integerField(&request, "width");
    const int64_t height = integerField(&request, "height");
    if (width < 1 || width > maxRasterDimension || height < 1 || height > maxRasterDimension)
        throw Error("atlas_view", "图志渲染尺寸无效");
    const double pixelsPerCell = numberField(&request, "pixelsPerCell");
    if (pixelsPerCell < 0.5 || pixelsPerCell > 96.0) throw Error("atlas_view", "图志缩放比例无效");
    const int64_t fadeMinutes = integerField(&request, "fadeMinutes");
    if (fadeMinutes < 20 || fadeMinutes > 10080) throw Error("atlas_view", "图志淡化时长无效");
    const RasterMode mode = parseMode(stringField(&request, "mode"));

    double centerBlockX = current.x;
    double centerBlockZ = current.z;
    int32_t layerId = current.layer;
    bool detached = false;
    if (cJSON_HasObjectItem(&request, "worldSession") &&
        integerField(&request, "worldSession") == static_cast<int64_t>(session)) {
        centerBlockX = numberField(&request, "centerX");
        centerBlockZ = numberField(&request, "centerZ");
        if (centerBlockX < -worldLimit || centerBlockX > worldLimit ||
            centerBlockZ < -worldLimit || centerBlockZ > worldLimit)
            throw Error("atlas_view", "图志坐标无效");
        const int64_t id = integerField(&request, "layer");
        if (id < INT32_MIN || id > INT32_MAX || !history.contains(static_cast<int32_t>(id)))
            throw Error("atlas_view", "图志层不存在");
        layerId = static_cast<int32_t>(id);
        detached = true;
    }
    const Layer& selected = history.at(layerId);
    double referenceY = current.y;
    if (detached || layerId != current.layer) {
        const auto sample = exactHeightAt(selected,
            static_cast<int32_t>(std::floor(centerBlockX)), static_cast<int32_t>(std::floor(centerBlockZ)));
        if (sample) referenceY = *sample;
    }

    RasterRequest view;
    view.width = static_cast<int>(width);
    view.height = static_cast<int>(height);
    view.centerX = centerBlockX / static_cast<double>(cellWidth);
    view.centerZ = centerBlockZ / static_cast<double>(cellWidth);
    view.referenceY = referenceY;
    view.pixelsPerCell = pixelsPerCell;
    view.fadeMinutes = static_cast<int>(fadeMinutes);
    view.mode = mode;
    view.layerId = layerId;
    view.dimension = current.dimension;
    view.night = current.night.value_or(false);
    view.dark = optionalBool(&request, "dark", false);
    view.contours = optionalBool(&request, "contours", true);
    view.details = optionalBool(&request, "details", true);

    const RasterMetrics metrics = renderLayerRaster(selected, current, view, rgbaOut);
    cJSON* out = result.get();
    cJSON_AddNumberToObject(out, "pageLayer", layerId);
    cJSON_AddBoolToObject(out, "editable", editable(layerId));
    cJSON_AddNumberToObject(out, "centerX", centerBlockX);
    cJSON_AddNumberToObject(out, "centerZ", centerBlockZ);
    cJSON_AddNumberToObject(out, "referenceY", referenceY);
    cJSON_AddNumberToObject(out, "pixelsPerCell", pixelsPerCell);
    cJSON_AddNumberToObject(out, "rasterWidth", static_cast<int>(width));
    cJSON_AddNumberToObject(out, "rasterHeight", static_cast<int>(height));
    cJSON_AddBoolToObject(out, "hasElevation", metrics.hasElevation);
    cJSON_AddNumberToObject(out, "minElevation", metrics.minY);
    cJSON_AddNumberToObject(out, "maxElevation", metrics.maxY);
    cJSON_AddNumberToObject(out, "contourInterval", metrics.contourInterval);
    cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(out, "explored"), selected.tiles.size());
    cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(out, "walked"), selected.steps.size());
    addNotes(*result, notes);
    return result;
}

Json Journal::pick(const cJSON& request, uint64_t session) const {
    Json result = object();
    if (!enabled || current.world.empty() || current.session != session ||
        integerField(&request, "worldSession") != static_cast<int64_t>(session)) {
        cJSON_AddBoolToObject(result.get(), "found", false);
        return result;
    }
    const int64_t id = integerField(&request, "layer");
    if (id < INT32_MIN || id > INT32_MAX || !history.contains(static_cast<int32_t>(id))) {
        cJSON_AddBoolToObject(result.get(), "found", false);
        return result;
    }
    const Layer& selected = history.at(static_cast<int32_t>(id));
    const double centerBlockX = numberField(&request, "centerX");
    const double centerBlockZ = numberField(&request, "centerZ");
    const double referenceY = numberField(&request, "referenceY");
    const double pixelsPerCell = numberField(&request, "pixelsPerCell");
    const double dx = numberField(&request, "dx");
    const double dy = numberField(&request, "dy");
    const RasterMode mode = parseMode(stringField(&request, "mode"));

    constexpr double isoDiagonal = 0.7071067811865475;
    constexpr double isoPitch = 0.56;
    constexpr double isoRise = 0.18;
    const double centerCellX = centerBlockX / cellWidth;
    const double centerCellZ = centerBlockZ / cellWidth;

    if (mode == RasterMode::Relief) {
        const double baseEast = (dy / isoPitch + dx) / (2.0 * isoDiagonal * pixelsPerCell);
        const double baseSouth = (dy / isoPitch - dx) / (2.0 * isoDiagonal * pixelsPerCell);
        const int32_t approxX = static_cast<int32_t>(std::floor(centerCellX + baseEast));
        const int32_t approxZ = static_cast<int32_t>(std::floor(centerCellZ + baseSouth));
        constexpr int32_t pickRadius = 18;
        bool matched = false;
        int32_t bestDiag = std::numeric_limits<int32_t>::min();
        int32_t hitX = 0, hitY = 0, hitZ = 0;
        for (int32_t cx = approxX - pickRadius; cx <= approxX + pickRadius; ++cx) {
            auto it = selected.tiles.lower_bound({cx, approxZ - pickRadius});
            while (it != selected.tiles.end() && it->first.x == cx && it->first.z <= approxZ + pickRadius) {
                const Tile& tile = it->second;
                const int32_t cz = it->first.z;
                ++it;
                if (tile.material == Terrain::Unknown) continue;
                const double liftedDy = dy + (tile.y - referenceY) * isoRise * pixelsPerCell;
                const double u = centerCellX + (liftedDy / isoPitch + dx) / (2.0 * isoDiagonal * pixelsPerCell);
                const double v = centerCellZ + (liftedDy / isoPitch - dx) / (2.0 * isoDiagonal * pixelsPerCell);
                if (static_cast<int32_t>(std::floor(u)) != cx || static_cast<int32_t>(std::floor(v)) != cz) continue;
                if (cx + cz >= bestDiag) {
                    bestDiag = cx + cz;
                    hitX = static_cast<int32_t>(std::floor(u * cellWidth));
                    hitZ = static_cast<int32_t>(std::floor(v * cellWidth));
                    hitY = exactHeightAt(selected, hitX, hitZ).value_or(tile.y);
                    matched = true;
                }
            }
        }
        cJSON_AddBoolToObject(result.get(), "found", matched);
        if (matched) {
            cJSON_AddNumberToObject(result.get(), "x", hitX);
            cJSON_AddNumberToObject(result.get(), "y", hitY);
            cJSON_AddNumberToObject(result.get(), "z", hitZ);
        }
        return result;
    }

    const double cellOffsetX = mode == RasterMode::Plan
        ? dx / pixelsPerCell
        : (dy / isoPitch + dx) / (2.0 * isoDiagonal * pixelsPerCell);
    const double cellOffsetZ = mode == RasterMode::Plan
        ? dy / pixelsPerCell
        : (dy / isoPitch - dx) / (2.0 * isoDiagonal * pixelsPerCell);
    const int32_t bx = static_cast<int32_t>(std::floor((centerCellX + cellOffsetX) * cellWidth));
    const int32_t bz = static_cast<int32_t>(std::floor((centerCellZ + cellOffsetZ) * cellWidth));
    const auto height = exactHeightAt(selected, bx, bz);
    cJSON_AddBoolToObject(result.get(), "found", height.has_value());
    if (height) {
        cJSON_AddNumberToObject(result.get(), "x", bx);
        cJSON_AddNumberToObject(result.get(), "y", *height);
        cJSON_AddNumberToObject(result.get(), "z", bz);
    }
    return result;
}

void Journal::syncMarkerCache() {
    WorldMarkers next;
    if (enabled && !current.world.empty()) {
        next.ready = true;
        next.hudVisible = current.hudVisible.value_or(true);
        next.session = current.session;
        next.markers = notes.markers;
    }
    std::lock_guard lock(markerCacheMutex);
    markerCache = std::move(next);
}

Journal::WorldMarkers Journal::worldMarkerSnapshot(uint64_t session) const {
    // Read from dedicated markerCacheMutex so 60-120Hz HUD queries never block on rasterization.
    std::lock_guard lock(markerCacheMutex);
    if (!markerCache.ready || markerCache.session != session) return {};
    return markerCache;
}

}
