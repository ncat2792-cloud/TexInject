#include "SpatialAudio.h"
#include <algorithm>
#include <cassert>
#include <cmath>

namespace infinite {
namespace {
constexpr double percentScale = 100.0;
constexpr float minimumDirectionDistance = 0.05f;
}

Json SpatialAudio::schema() {
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    for (const Field& field : {rear, side, nearBoost, nearRadiusField, far, farStartField}) {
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

int SpatialAudio::setting(const cJSON& request, const Field& field) {
    const int64_t value = integerField(&request, field.key);
    if (value < field.minimum || value > field.maximum)
        throw Error("invalid_argument", std::string(field.label) + " 超出允许范围");
    return static_cast<int>(value);
}

Json SpatialAudio::statusLocked(bool ready) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", active);
    cJSON_AddNumberToObject(result.get(), rear.key, settings.rearPercent);
    cJSON_AddNumberToObject(result.get(), side.key, settings.sidePercent);
    cJSON_AddNumberToObject(result.get(), nearBoost.key, settings.nearBoostPercent);
    cJSON_AddNumberToObject(result.get(), nearRadiusField.key, settings.nearRadius);
    cJSON_AddNumberToObject(result.get(), far.key, settings.farPercent);
    cJSON_AddNumberToObject(result.get(), farStartField.key, settings.farStart);
    setString(result.get(), "reason", error);
    return result;
}

Json SpatialAudio::status(bool ready) const {
    std::lock_guard lock(mutex);
    return statusLocked(ready);
}

Json SpatialAudio::toggle(bool ready) {
    std::lock_guard lock(mutex);
    if (!active && !ready) throw Error("feature_unavailable", "空间音效增强需要 3D 声音 Hook 和相机快照");
    active = !active;
    if (active) error.clear();
    return statusLocked(ready);
}

Json SpatialAudio::setEnabled(bool ready, bool next) {
    if (next && !ready) throw Error("feature_unavailable", "空间音效增强需要 3D 声音 Hook 和相机快照");
    std::lock_guard lock(mutex);
    active = next;
    if (active) error.clear();
    return statusLocked(ready);
}

void SpatialAudio::configure(const cJSON& request) {
    const Settings next{setting(request, rear), setting(request, side), setting(request, nearBoost),
        setting(request, nearRadiusField), setting(request, far), setting(request, farStartField)};
    std::lock_guard lock(mutex);
    settings = next;
}

float SpatialAudio::apply(const std::optional<SoundHistory::Listener>& listener, std::array<float, 3> position,
    float volume) const {
    std::lock_guard lock(mutex);
    if (!active) return volume;
    assert(listener.has_value());
    const SoundHistory::Listener& sample = *listener;
    const float dx = position[0] - sample.eye[0];
    const float dy = position[1] - sample.eye[1];
    const float dz = position[2] - sample.eye[2];
    const float horizontal = std::hypot(dx, dz);
    const float distance = std::sqrt(horizontal * horizontal + dy * dy);
    float factor = 1.0f;
    if (horizontal >= minimumDirectionDistance) {
        const float directionX = dx / horizontal;
        const float directionZ = dz / horizontal;
        const float front = directionX * sample.forward[0] + directionZ * sample.forward[2];
        const float sideAmount = std::abs(directionX * sample.right[0] + directionZ * sample.right[2]);
        if (front < 0)
            factor += (static_cast<float>(settings.rearPercent) / static_cast<float>(percentScale) - 1.0f) * -front;
        factor *= 1.0f + (static_cast<float>(settings.sidePercent) / static_cast<float>(percentScale) - 1.0f) *
            sideAmount;
    }
    if (distance < static_cast<float>(settings.nearRadius)) {
        const float proximity = 1.0f - distance / static_cast<float>(settings.nearRadius);
        factor *= 1.0f + static_cast<float>(settings.nearBoostPercent) / static_cast<float>(percentScale) * proximity;
    }
    if (distance > static_cast<float>(settings.farStart)) {
        const float blend = std::min(1.0f, (distance - static_cast<float>(settings.farStart)) /
            std::max(static_cast<float>(settings.farStart), 1.0f));
        factor *= 1.0f + (static_cast<float>(settings.farPercent) / static_cast<float>(percentScale) - 1.0f) * blend;
    }
    return volume * factor;
}

void SpatialAudio::reset(bool session) {
    std::lock_guard lock(mutex);
    if (session) {
        active = false;
        error.clear();
    }
}

void SpatialAudio::fail(const Error& failure) {
    std::lock_guard lock(mutex);
    error = failure.what();
}

bool SpatialAudio::enabled() const {
    std::lock_guard lock(mutex);
    return active;
}

}
