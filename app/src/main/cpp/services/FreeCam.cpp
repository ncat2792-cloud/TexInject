#include "FreeCam.h"
#include <cassert>
#include <cmath>

namespace infinite {
namespace {
constexpr float maximumAxisMagnitude = 1.0001f;
constexpr float maximumVerticalMagnitude = 2.0001f;
constexpr float percentScale = 100.0f;
constexpr double maximumFrameGapSeconds = 0.75;
constexpr std::chrono::milliseconds sampleExpiry{650};
constexpr std::chrono::milliseconds manualInputExpiry{250};

bool finiteArray(const std::array<float, 3>& value) {
    return std::isfinite(value[0]) && std::isfinite(value[1]) && std::isfinite(value[2]);
}
}

Json FreeCam::schema() {
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    for (const Field& field : {speed, sprint, smoothing}) {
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

int FreeCam::setting(const cJSON& request, const Field& field) {
    const int64_t value = integerField(&request, field.key);
    if (value < field.minimum || value > field.maximum)
        throw Error("invalid_argument", std::string(field.label) + " 超出允许范围");
    return static_cast<int>(value);
}

Json FreeCam::statusLocked(bool ready) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", enabled);
    cJSON_AddNumberToObject(result.get(), speed.key, speedValue);
    cJSON_AddNumberToObject(result.get(), sprint.key, sprintPercent);
    cJSON_AddNumberToObject(result.get(), smoothing.key, smoothingMs);
    cJSON_AddBoolToObject(result.get(), "positioned", hasPosition);
    setString(result.get(), "reason", error);
    return result;
}

Json FreeCam::status(bool ready) const {
    std::lock_guard lock(mutex);
    return statusLocked(ready);
}

Json FreeCam::toggle(bool ready) {
    std::lock_guard lock(mutex);
    if (!enabled && !ready) throw Error("feature_unavailable", "自由视角需要相机、玩家输入和动作端口");
    enabled = !enabled;
    if (enabled) error.clear();
    else clearLocked(revision);
    return statusLocked(ready);
}

Json FreeCam::setEnabled(bool ready, bool next) {
    if (next && !ready) throw Error("feature_unavailable", "自由视角需要相机、玩家输入和动作端口");
    std::lock_guard lock(mutex);
    enabled = next;
    if (enabled) error.clear();
    else clearLocked(revision);
    return statusLocked(ready);
}

void FreeCam::configure(const cJSON& request) {
    const int nextSpeed = setting(request, speed);
    const int nextSprint = setting(request, sprint);
    const int nextSmoothing = setting(request, smoothing);
    std::lock_guard lock(mutex);
    speedValue = nextSpeed;
    sprintPercent = nextSprint;
    smoothingMs = nextSmoothing;
}

void FreeCam::setManualInput(float forward, float right, float up, Clock::time_point now) {
    if (!std::isfinite(forward) || !std::isfinite(right) || !std::isfinite(up) ||
        std::abs(forward) > maximumAxisMagnitude || std::abs(right) > maximumAxisMagnitude ||
        std::abs(up) > maximumVerticalMagnitude)
        throw Error("invalid_argument", "自由视角摇杆输入超出范围");
    std::lock_guard lock(mutex);
    if (!enabled) return;
    manual = {forward, right, up};
    manualUpdated = now;
}

FreeCam::ManualInput FreeCam::manualInput(Clock::time_point now) const {
    std::lock_guard lock(mutex);
    if (!enabled || manualUpdated == Clock::time_point{} || now < manualUpdated ||
        now - manualUpdated > manualInputExpiry)
        return {};
    return manual;
}

void FreeCam::clearManualInput() {
    std::lock_guard lock(mutex);
    manual = {};
    manualUpdated = {};
}

void FreeCam::clearLocked(uint64_t world) {
    revision = world;
    hasPosition = false;
    eye = {};
    velocity = {};
    updated = {};
    manual = {};
    manualUpdated = {};
}

void FreeCam::observe(uint64_t world, std::array<float, 3> currentEye, std::array<float, 3> right,
    std::array<float, 3> forward, float strafe, float advance, bool sprinting, Clock::time_point now,
    float vertical) {
    if (!finiteArray(currentEye) || !finiteArray(right) || !finiteArray(forward) || !std::isfinite(strafe) ||
        !std::isfinite(advance) || !std::isfinite(vertical) || std::abs(strafe) > maximumAxisMagnitude ||
        std::abs(advance) > maximumAxisMagnitude || std::abs(vertical) > maximumVerticalMagnitude)
        throw Error("free_camera_input", "自由相机输入无效");
    std::lock_guard lock(mutex);
    if (!enabled) return;
    if (revision != world || !hasPosition) {
        clearLocked(world);
        eye = currentEye;
        hasPosition = true;
        updated = now;
        return;
    }
    const double seconds = std::chrono::duration<double>(now - updated).count();
    if (seconds <= 0) return;
    if (seconds > maximumFrameGapSeconds) {
        velocity = {};
        updated = now;
        return;
    }
    std::array<float, 3> direction{};
    for (size_t axis = 0; axis < direction.size(); ++axis)
        direction[axis] = right[axis] * strafe + forward[axis] * advance;
    const float horizontalLen = std::hypot(direction[0], direction[2]);
    if (horizontalLen > 1.0f) {
        direction[0] /= horizontalLen;
        direction[2] /= horizontalLen;
    }
    direction[1] += vertical;
    const float scale = static_cast<float>(speedValue) *
        (sprinting ? static_cast<float>(sprintPercent) / percentScale : 1.0f);
    const float tau = static_cast<float>(smoothingMs) / 1000.0f;
    const float alpha = 1.0f - std::exp(-static_cast<float>(seconds) / tau);
    for (size_t axis = 0; axis < velocity.size(); ++axis) {
        const float target = direction[axis] * scale;
        velocity[axis] += (target - velocity[axis]) * alpha;
        eye[axis] += velocity[axis] * static_cast<float>(seconds);
    }
    updated = now;
}

std::optional<std::array<float, 3>> FreeCam::position(uint64_t world, Clock::time_point now) const {
    std::lock_guard lock(mutex);
    if (!enabled || !hasPosition || revision != world || now - updated > sampleExpiry) return std::nullopt;
    return eye;
}

void FreeCam::reset(bool session) {
    std::lock_guard lock(mutex);
    clearLocked(0);
    if (session) {
        enabled = false;
        error.clear();
    }
}

void FreeCam::fail(const Error& failure) {
    std::lock_guard lock(mutex);
    error = failure.what();
}

bool FreeCam::active() const {
    std::lock_guard lock(mutex);
    return enabled;
}

}
