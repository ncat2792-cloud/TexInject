#include "EntityOutline.h"
#include "services/StyleFields.h"

namespace infinite::game {

Json EntityOutline::schema() {
    Json fields(cJSON_CreateArray(), cJSON_Delete);

    cJSON* through = cJSON_CreateObject();
    cJSON_AddItemToArray(fields.get(), through);
    setString(through, "key", "throughWalls");
    setString(through, "label", "穿墙显示实体轮廓");
    setString(through, "type", "boolean");
    cJSON_AddBoolToObject(through, "default", true);

    style::addIntegerField(*fields, "lineWidth", "轮廓线宽", minLineWidth, maxLineWidth, 2, "px");
    style::addIntegerField(*fields, "glowPercent", "外发光强度", style::minGlowPercent,
        style::maxGlowPercent, style::defaultGlowPercent, "%");
    style::addColorField(*fields, "color", "轮廓颜色", style::defaultRgb);
    return fields;
}

Json EntityOutline::statusLocked(bool ready) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", active);
    cJSON_AddBoolToObject(result.get(), "throughWalls", seeThrough);
    cJSON_AddNumberToObject(result.get(), "lineWidth", strokeWidth);
    cJSON_AddNumberToObject(result.get(), "glowPercent", glowValue);
    setString(result.get(), "color", tintHex);
    cJSON_AddNumberToObject(result.get(), "entities", static_cast<double>(entityCount));
    cJSON_AddNumberToObject(result.get(), "triangles", static_cast<double>(triangleCount));
    setString(result.get(), "reason", error);
    return result;
}

Json EntityOutline::status(bool ready) const {
    std::lock_guard lock(mutex);
    return statusLocked(ready);
}

Json EntityOutline::toggle(bool ready) {
    std::lock_guard lock(mutex);
    if (!active && !ready) throw Error("feature_unavailable", "实体描边需要 3D 模型渲染、相机与世界渲染入口");
    active = !active;
    error.clear();
    if (!active) clearStatsLocked();
    return statusLocked(ready);
}

Json EntityOutline::setEnabled(bool ready, bool enabled) {
    std::lock_guard lock(mutex);
    if (enabled && !ready) throw Error("feature_unavailable", "实体描边需要 3D 模型渲染、相机与世界渲染入口");
    active = enabled;
    error.clear();
    if (!active) clearStatsLocked();
    return statusLocked(ready);
}

Json EntityOutline::configure(bool ready, const cJSON& request) {
    std::lock_guard lock(mutex);
    bool nextThrough = seeThrough;
    int nextWidth = strokeWidth;
    int nextGlow = glowValue;
    uint32_t nextRgb = tint & 0x00ffffffU;

    if (const cJSON* item = cJSON_GetObjectItemCaseSensitive(&request, "throughWalls")) {
        if (!cJSON_IsBool(item)) throw Error("invalid_argument", "throughWalls 必须为布尔值");
        nextThrough = cJSON_IsTrue(item);
    }
    style::applyPatch(request, nextRgb, nextGlow, &nextWidth);

    seeThrough = nextThrough;
    strokeWidth = nextWidth;
    glowValue = nextGlow;
    tint = 0xff000000U | nextRgb;
    tintHex = style::formatHexRgb(nextRgb);
    return statusLocked(ready);
}

void EntityOutline::restoreSettings(const cJSON& values) {
    configure(true, values);
}

bool EntityOutline::enabled() const {
    std::lock_guard lock(mutex);
    return active;
}

bool EntityOutline::throughWalls() const {
    std::lock_guard lock(mutex);
    return seeThrough;
}

EntityOutline::Style EntityOutline::style() const {
    std::lock_guard lock(mutex);
    return {tint, static_cast<float>(strokeWidth), static_cast<float>(glowValue) / 100.0f, seeThrough};
}

void EntityOutline::recordStats(size_t entities, size_t triangles) {
    std::lock_guard lock(mutex);
    entityCount = entities;
    triangleCount = triangles;
}

void EntityOutline::reset(bool session) {
    std::lock_guard lock(mutex);
    if (session) active = false;
    error.clear();
    clearStatsLocked();
}

void EntityOutline::leave() {
    std::lock_guard lock(mutex);
    clearStatsLocked();
}

void EntityOutline::failed(const Error& failure) {
    std::lock_guard lock(mutex);
    active = false;
    error = failure.what();
    clearStatsLocked();
}

void EntityOutline::clearStatsLocked() {
    entityCount = 0;
    triangleCount = 0;
}

}
