#include "BuildingFeature.h"
#include "Startup.h"
#include <algorithm>
#include <charconv>

namespace infinite {
void saveFeatureSettings(const char* id, const cJSON& settings);
}

namespace infinite::game {
namespace {
Json unavailable(const char* reason) {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", false);
    setString(result.get(), "reason", reason);
    return result;
}

building::Document::Position position(const cJSON& arguments, const char* key) {
    const cJSON* values = cJSON_GetObjectItemCaseSensitive(&arguments, key);
    if (!cJSON_IsArray(values) || cJSON_GetArraySize(values) != 3)
        throw Error("script_argument", "投影区域需要三维坐标");
    building::Document::Position result;
    for (size_t axis = 0; axis < result.size(); ++axis) {
        const cJSON* value = cJSON_GetArrayItem(values, static_cast<int>(axis));
        const int32_t limit = axis == 1 ? 4096 : 30000000;
        if (!cJSON_IsNumber(value) || value->valuedouble < -limit || value->valuedouble > limit || value->valuedouble != value->valueint)
            throw Error("script_argument", "投影区域坐标越界");
        result[axis] = value->valueint;
    }
    return result;
}

size_t cursor(const cJSON& arguments) {
    const std::string text = stringField(&arguments, "cursor");
    size_t result = 0;
    const std::from_chars_result parsed = std::from_chars(text.data(), text.data() + text.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
        throw Error("building_cursor", "投影游标无效");
    return result;
}

Json projectionPatch(const cJSON& arguments) {
    const cJSON* patch = cJSON_GetObjectItemCaseSensitive(&arguments, "patch");
    if (!cJSON_IsObject(patch)) throw Error("script_argument", "投影设置需要对象");
    Json values = object();
    for (const cJSON* field = patch->child; field; field = field->next) {
        const std::string_view key = field->string;
        if (key == "opacity" || key == "rangeChunks" || key == "outline")
            cJSON_AddItemToObject(values.get(), field->string, cJSON_Duplicate(field, true));
        else if (key == "layer") {
            if (!cJSON_IsObject(field)) throw Error("script_argument", "投影图层需要对象");
            for (const cJSON* layer = field->child; layer; layer = layer->next) {
                const std::string_view name = layer->string;
                const char* target = layer->string;
                if (name == "mode") target = "layerMode";
                else if (name == "space") target = "layerSpace";
                else if (name != "minY" && name != "maxY") throw Error("script_argument", "未知投影图层参数");
                cJSON_AddItemToObject(values.get(), target, cJSON_Duplicate(layer, true));
            }
            const std::string mode = stringField(field, "mode");
            if (!cJSON_HasObjectItem(field, "space")) setString(values.get(), "layerSpace", "relative");
            if (mode == "atOrAbove" || mode == "single" || mode == "range") integerField(field, "minY");
            else if (!cJSON_HasObjectItem(field, "minY")) cJSON_AddNumberToObject(values.get(), "minY", 0);
            if (mode == "atOrBelow" || mode == "range") integerField(field, "maxY");
            else if (!cJSON_HasObjectItem(field, "maxY")) cJSON_AddNumberToObject(values.get(), "maxY", 0);
        } else throw Error("script_argument", "未知投影设置");
    }
    return values;
}
} // namespace

Json BuildingFeature::scriptSettings() const {
    Json result = settings.json();
    cJSON_AddBoolToObject(result.get(), "ready", true);
    cJSON_AddBoolToObject(result.get(), "visible", projecting);
    cJSON* layer = cJSON_AddObjectToObject(result.get(), "layer");
    const std::array<std::pair<const char*, const char*>, 4> keys{{
        {"layerMode", "mode"}, {"layerSpace", "space"}, {"minY", "minY"}, {"maxY", "maxY"}}};
    for (const std::pair<const char*, const char*>& key : keys)
        cJSON_AddItemToObject(layer, key.second, cJSON_DetachItemFromObjectCaseSensitive(result.get(), key.first));
    return result;
}

Json BuildingFeature::scriptTargets(Startup& startup, const cJSON& arguments) const {
    const building::Document::Position low = position(arguments, "minimum"), high = position(arguments, "maximum");
    for (size_t axis = 0; axis < low.size(); ++axis)
        if (high[axis] < low[axis] || int64_t{high[axis]} - low[axis] >= 32)
            throw Error("script_argument", "投影区域每轴需要 1..32 格");
    const int64_t limit = integerField(&arguments, "limit");
    if (limit < 1 || limit > 64) throw Error("script_argument", "投影目标页长需要 1..64");
    const bool continuation = cJSON_HasObjectItem(&arguments, "cursor");
    const size_t offset = continuation ? cursor(arguments) : 0;
    std::shared_ptr<building::ChunkedProjection> source;
    building::Document::Position placement;
    uint64_t plan, context;
    {
        std::lock_guard lock(mutex);
        context = startup.worlds.revision();
        if (continuation && (stringField(&arguments, "plan") != std::to_string(revision) ||
            stringField(&arguments, "world") != std::to_string(context))) return unavailable("projection_source_changed");
        if (!projecting || world != context || projection == nullptr) {
            Json result = object();
            cJSON_AddBoolToObject(result.get(), "ready", true);
            setString(result.get(), "state", "no_projection");
            setString(result.get(), "worldRevision", std::to_string(context));
            cJSON_AddNullToObject(result.get(), "planIdentity");
            cJSON_AddNullToObject(result.get(), "nextCursor");
            cJSON_AddArrayToObject(result.get(), "targets");
            return result;
        }
        source = projection;
        placement = origin;
        plan = revision;
    }
    Json result = source->targets(placement, low, high, offset, static_cast<size_t>(limit));
    {
        std::lock_guard lock(mutex);
        if (!projecting || revision != plan || world != context || startup.worlds.revision() != context)
            return unavailable("projection_source_changed");
    }
    cJSON_AddBoolToObject(result.get(), "ready", true);
    setString(result.get(), "worldRevision", std::to_string(context));
    setString(result.get(), "planIdentity", std::to_string(plan));
    return result;
}

Json BuildingFeature::script(Startup& startup, const cJSON& arguments) {
    const std::string command = stringField(&arguments, "command");
    if (command == "build") return build(startup, arguments);
    if (command == "execution") return execution();
    if (command == "resumeExecution") return resumeExecution(startup);
    if (command == "undoExecution") return undoExecution(startup);
    if (command == "cancelExecution") return cancelExecution();
    if (command == "targets") return scriptTargets(startup, arguments);
    if (command == "settings") {
        std::lock_guard lock(mutex);
        return scriptSettings();
    }
    if (command == "configure") {
        const Json patch = projectionPatch(arguments);
        std::lock_guard lock(mutex);
        building::ProjectionSettings next = settings;
        next.patch(*patch);
        saveFeatureSettings("building", *next.json());
        settings = next;
        return scriptSettings();
    }
    if (command == "importProgress") {
        Json result = status();
        const bool loaded = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result.get(), "ready"));
        cJSON_AddBoolToObject(result.get(), "ready", true);
        setString(result.get(), "state", loaded ? "ready" : "idle");
        return result;
    }
    if (command == "exportProgress") {
        Json result = worldExportStatus();
        cJSON_AddBoolToObject(result.get(), "ready", true);
        return result;
    }
    if (command == "exportTravelTarget") {
        std::lock_guard lock(mutex);
        Json result = object();
        cJSON_AddBoolToObject(result.get(), "ready", true);
        cJSON_AddNumberToObject(result.get(), "completed", static_cast<double>(worldExport.scanned));
        cJSON_AddNumberToObject(result.get(), "total", static_cast<double>(worldExport.total));
        if (worldExport.state == WorldExport::State::Capturing && worldExport.scanned < worldExport.total) {
            const int32_t tx = std::clamp(worldExport.minimum[0] + worldExport.curCx * 16 + 8, worldExport.minimum[0], worldExport.maximum[0]);
            const int32_t ty = std::clamp(worldExport.minimum[1] + worldExport.curCy * 16 + 8, worldExport.minimum[1], worldExport.maximum[1]);
            const int32_t tz = std::clamp(worldExport.minimum[2] + worldExport.curCz * 16 + 8, worldExport.minimum[2], worldExport.maximum[2]);
            cJSON_AddBoolToObject(result.get(), "active", true);
            cJSON* target = cJSON_AddObjectToObject(result.get(), "target");
            cJSON_AddNumberToObject(target, "x", static_cast<double>(tx));
            cJSON_AddNumberToObject(target, "y", static_cast<double>(ty));
            cJSON_AddNumberToObject(target, "z", static_cast<double>(tz));
        } else {
            cJSON_AddBoolToObject(result.get(), "active", false);
            cJSON_AddNullToObject(result.get(), "target");
        }
        return result;
    }
    if (command == "printerProgress") {
        Json result = execution();
        cJSON_AddBoolToObject(result.get(), "ready", true);
        return result;
    }
    if (command == "beginExport") {
        Json result = beginWorldExport(startup, arguments);
        cJSON_AddBoolToObject(result.get(), "ready", true);
        return result;
    }
    if (command == "cancelExport") {
        Json result = cancelWorldExport();
        cJSON_AddBoolToObject(result.get(), "ready", true);
        return result;
    }
    throw Error("script_argument", "未知建筑脚本操作");
}

}
