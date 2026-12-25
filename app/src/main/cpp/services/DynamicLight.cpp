#include "DynamicLight.h"
#include <algorithm>
#include <cassert>
#include <cmath>

namespace infinite {
namespace {
constexpr double percentScale = 100.0;
}

Json DynamicLight::schema() {
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    for (const Field& field : {radius, intensity}) {
        cJSON* row = cJSON_CreateObject();
        cJSON_AddItemToArray(fields.get(), row);
        setString(row, "key", field.key);
        setString(row, "label", field.label);
        setString(row, "unit", field.unit);
        setString(row, "type", "integer");
        cJSON_AddNumberToObject(row, "min", field.minimum);
        cJSON_AddNumberToObject(row, "max", field.maximum);
        cJSON_AddNumberToObject(row, "default", field.initial);
    }
    return fields;
}

int DynamicLight::setting(const cJSON& request, const Field& field) {
    const int64_t value = integerField(&request, field.key);
    if (value < field.minimum || value > field.maximum)
        throw Error("invalid_argument", std::string(field.label) + " 超出允许范围");
    return static_cast<int>(value);
}

Json DynamicLight::statusLocked(bool ready) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", active);
    cJSON_AddBoolToObject(result.get(), "illuminating", active && holdingLight);
    cJSON_AddNumberToObject(result.get(), "lightLevel", active ? lightLevel : 0);
    cJSON_AddNumberToObject(result.get(), radius.key, radiusPercent);
    cJSON_AddNumberToObject(result.get(), intensity.key, intensityPercent);
    setString(result.get(), "reason", error);
    return result;
}

Json DynamicLight::status(bool ready) const {
    std::lock_guard lock(mutex);
    return statusLocked(ready);
}

Json DynamicLight::toggle(bool ready) {
    std::lock_guard lock(mutex);
    if (!active && !ready) throw Error("feature_unavailable", "动态光源需要库存、世界渲染和相机入口");
    active = !active;
    if (active) error.clear();
    else { holdingLight = false; lightLevel = 0; }
    return statusLocked(ready);
}

Json DynamicLight::setEnabled(bool ready, bool next) {
    if (next && !ready) throw Error("feature_unavailable", "动态光源需要库存、世界渲染和相机入口");
    std::lock_guard lock(mutex);
    active = next;
    if (active) error.clear();
    else { holdingLight = false; lightLevel = 0; }
    return statusLocked(ready);
}

void DynamicLight::configure(const cJSON& request) {
    const int nextRadius = setting(request, radius);
    const int nextIntensity = setting(request, intensity);
    std::lock_guard lock(mutex);
    radiusPercent = nextRadius;
    intensityPercent = nextIntensity;
}

void DynamicLight::observe(bool heldLight, Clock::time_point now) {
    std::lock_guard lock(mutex);
    holdingLight = active && heldLight;
    lightLevel = holdingLight ? 14 : 0;
    updated = now;
}

void DynamicLight::observeLevel(int level, Clock::time_point now) {
    std::lock_guard lock(mutex);
    lightLevel = active ? std::clamp(level, 0, 15) : 0;
    holdingLight = lightLevel > 0;
    updated = now;
}

int DynamicLight::scaledLevel(int baseLevel) const {
    if (baseLevel <= 0) return 0;
    std::lock_guard lock(mutex);
    if (!active) return 0;
    if (intensityPercent >= 95 && intensityPercent <= 105) return std::clamp(baseLevel, 1, 15);
    const int scaled = static_cast<int>(std::lround(baseLevel * (intensityPercent / percentScale)));
    return std::clamp(scaled, 1, 15);
}

std::optional<DynamicLight::Glow> DynamicLight::glow(Clock::time_point now) const {
    constexpr std::chrono::milliseconds sampleExpiry{500};
    std::lock_guard lock(mutex);
    if (!active || !holdingLight || now - updated > sampleExpiry) return std::nullopt;
    return Glow{static_cast<float>(radiusPercent) / static_cast<float>(percentScale),
        static_cast<float>(intensityPercent) / static_cast<float>(percentScale)};
}

void DynamicLight::reset(bool session) {
    std::lock_guard lock(mutex);
    holdingLight = false;
    lightLevel = 0;
    updated = {};
    if (session) {
        active = false;
        error.clear();
    }
}

void DynamicLight::fail(const Error& failure) {
    std::lock_guard lock(mutex);
    error = failure.what();
}

bool DynamicLight::enabled() const {
    std::lock_guard lock(mutex);
    return active;
}

}
