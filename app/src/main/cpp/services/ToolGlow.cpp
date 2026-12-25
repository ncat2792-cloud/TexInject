#include "ToolGlow.h"
#include <cmath>

namespace infinite {
namespace {
constexpr float percentScale = 100.0f;
constexpr std::chrono::milliseconds sampleExpiry{500};
}

Json ToolGlow::schema() {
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

int ToolGlow::setting(const cJSON& request, const Field& field) {
    const int64_t value = integerField(&request, field.key);
    if (value < field.minimum || value > field.maximum)
        throw Error("invalid_argument", std::string(field.label) + " 超出允许范围");
    return static_cast<int>(value);
}

Json ToolGlow::statusLocked(bool ready) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", active);
    cJSON_AddBoolToObject(result.get(), "glowing", active && glowing);
    cJSON_AddNumberToObject(result.get(), radius.key, radiusValue);
    cJSON_AddNumberToObject(result.get(), intensity.key, intensityValue);
    setString(result.get(), "reason", error);
    return result;
}

Json ToolGlow::status(bool ready) const {
    std::lock_guard lock(mutex);
    return statusLocked(ready);
}

Json ToolGlow::toggle(bool ready) {
    std::lock_guard lock(mutex);
    if (!active && !ready) throw Error("feature_unavailable", "工具描边需要库存和世界渲染入口");
    active = !active;
    if (active) error.clear();
    else glowing = false;
    return statusLocked(ready);
}

Json ToolGlow::setEnabled(bool ready, bool next) {
    if (next && !ready) throw Error("feature_unavailable", "工具描边需要库存和世界渲染入口");
    std::lock_guard lock(mutex);
    active = next;
    if (active) error.clear();
    else glowing = false;
    return statusLocked(ready);
}

void ToolGlow::configure(const cJSON& request) {
    const int nextRadius = setting(request, radius);
    const int nextIntensity = setting(request, intensity);
    std::lock_guard lock(mutex);
    radiusValue = nextRadius;
    intensityValue = nextIntensity;
}

void ToolGlow::observe(bool heldTool, Clock::time_point now) {
    std::lock_guard lock(mutex);
    glowing = active && heldTool;
    updated = now;
}

std::optional<ToolGlow::Glow> ToolGlow::glow(Clock::time_point now) const {
    std::lock_guard lock(mutex);
    if (!active || !glowing || now - updated > sampleExpiry) return std::nullopt;
    return Glow{static_cast<float>(radiusValue) / percentScale, static_cast<float>(intensityValue) / percentScale};
}

void ToolGlow::reset(bool session) {
    std::lock_guard lock(mutex);
    glowing = false;
    updated = {};
    if (session) {
        active = false;
        error.clear();
    }
}

void ToolGlow::fail(const Error& failure) {
    std::lock_guard lock(mutex);
    error = failure.what();
}

bool ToolGlow::enabled() const {
    std::lock_guard lock(mutex);
    return active;
}

}
