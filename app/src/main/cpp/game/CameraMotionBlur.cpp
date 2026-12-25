#include "CameraMotionBlur.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace infinite::game {
namespace {
struct Field {
    const char* key;
    const char* label;
    const char* unit;
    int minimum;
    int maximum;
    int initial;
};

constexpr Field pixelsPerRadianPerSecond{
    "pixelsPerRadianPerSecond", "角度响应", "像素", 1, 128, 24};
constexpr Field maximumBlurPixels{"maximumBlurPixels", "最大模糊", "像素", 1, 32, 12};
constexpr Field minimumAngularVelocity{"minimumAngularVelocity", "最小角速度", "毫弧度/秒", 1, 1000, 30};
constexpr std::chrono::milliseconds maximumSampleInterval{250};
constexpr double minimumAxisLength = 0.000001;
constexpr float minimumBlurRadius = 0.15f;

int setting(const cJSON& arguments, const Field& field) {
    const int64_t value = integerField(&arguments, field.key);
    if (value < field.minimum || value > field.maximum)
        throw Error("invalid_argument", std::string(field.label) + " 超出范围");
    return static_cast<int>(value);
}

double dot(const std::array<float, 3>& first, const std::array<float, 3>& second) {
    return double(first[0]) * second[0] + double(first[1]) * second[1] + double(first[2]) * second[2];
}

std::array<double, 3> cross(const std::array<float, 3>& first, const std::array<float, 3>& second) {
    return {
        double(first[1]) * second[2] - double(first[2]) * second[1],
        double(first[2]) * second[0] - double(first[0]) * second[2],
        double(first[0]) * second[1] - double(first[1]) * second[0]
    };
}

std::optional<std::array<float, 3>> average(
    const std::array<float, 3>& first, const std::array<float, 3>& second) {
    std::array<float, 3> result;
    for (size_t axis = 0; axis < result.size(); ++axis)
        result[axis] = (first[axis] + second[axis]) * 0.5f;
    const double length = std::hypot(result[0], result[1], result[2]);
    if (length <= minimumAxisLength) return {};
    for (float& component : result) component = static_cast<float>(component / length);
    return result;
}
}

CameraMotionBlur::CameraMotionBlur()
    : settings{pixelsPerRadianPerSecond.initial, maximumBlurPixels.initial, minimumAngularVelocity.initial} {}

Json CameraMotionBlur::schema() {
    Json result(cJSON_CreateArray(), cJSON_Delete);
    const std::array<Field, 3> fields{pixelsPerRadianPerSecond, maximumBlurPixels, minimumAngularVelocity};
    for (const Field& field : fields) {
        cJSON* row = cJSON_CreateObject();
        cJSON_AddItemToArray(result.get(), row);
        setString(row, "key", field.key);
        setString(row, "label", field.label);
        setString(row, "unit", field.unit);
        setString(row, "type", "integer");
        cJSON_AddNumberToObject(row, "min", field.minimum);
        cJSON_AddNumberToObject(row, "max", field.maximum);
        cJSON_AddNumberToObject(row, "default", field.initial);
    }
    return result;
}

Json CameraMotionBlur::statusLocked(bool ready) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", active);
    cJSON_AddNumberToObject(result.get(), pixelsPerRadianPerSecond.key, settings.pixelsPerRadianPerSecond);
    cJSON_AddNumberToObject(result.get(), maximumBlurPixels.key, settings.maximumBlurPixels);
    cJSON_AddNumberToObject(result.get(), minimumAngularVelocity.key, settings.minimumAngularVelocity);
    setString(result.get(), "reason", error);
    return result;
}

Json CameraMotionBlur::status(bool ready) const {
    std::lock_guard lock(mutex);
    return statusLocked(ready);
}

Json CameraMotionBlur::toggle(bool ready) {
    std::lock_guard lock(mutex);
    active = !active;
    error.clear();
    clearLocked();
    return statusLocked(ready);
}

Json CameraMotionBlur::setEnabled(bool ready, bool enabled) {
    std::lock_guard lock(mutex);
    active = enabled;
    error.clear();
    clearLocked();
    return statusLocked(ready);
}

Json CameraMotionBlur::configure(bool ready, const cJSON& arguments) {
    const Settings next{
        setting(arguments, pixelsPerRadianPerSecond),
        setting(arguments, maximumBlurPixels),
        setting(arguments, minimumAngularVelocity)
    };
    std::lock_guard lock(mutex);
    settings = next;
    error.clear();
    clearLocked();
    return statusLocked(ready);
}

bool CameraMotionBlur::enabled() const {
    std::lock_guard lock(mutex);
    return active;
}

std::optional<CameraMotionBlur::Blur> CameraMotionBlur::sample(
    uint64_t world, const CameraSnapshot::View& view, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!active) return {};

    const Previous current{world, view.right, view.up, view.forward, now};
    if (!previous || previous->world != world) {
        previous = current;
        return {};
    }
    const Previous prior = *previous;
    const double elapsed = std::chrono::duration<double>(now - prior.time).count();
    if (elapsed <= 0 || now - prior.time > maximumSampleInterval) {
        previous = current;
        return {};
    }

    const std::array<double, 3> axis = cross(prior.forward, current.forward);
    const double axisLength = std::hypot(axis[0], axis[1], axis[2]);
    const double cosine = std::clamp(dot(prior.forward, current.forward), -1.0, 1.0);
    const double angle = std::atan2(axisLength, cosine);
    const double angularVelocityMilliRadians = angle / elapsed * 1000.0;
    previous = current;
    if (axisLength <= minimumAxisLength ||
        angularVelocityMilliRadians < settings.minimumAngularVelocity) return {};

    const std::optional<std::array<float, 3>> cameraRight = average(prior.right, current.right);
    const std::optional<std::array<float, 3>> cameraUp = average(prior.up, current.up);
    if (!cameraRight || !cameraUp) return {};
    const double horizontal = axis[0] * (*cameraUp)[0] + axis[1] * (*cameraUp)[1] + axis[2] * (*cameraUp)[2];
    const double vertical = axis[0] * (*cameraRight)[0] + axis[1] * (*cameraRight)[1] + axis[2] * (*cameraRight)[2];
    const double screenLength = std::hypot(horizontal, vertical);
    if (screenLength <= minimumAxisLength) return {};

    const float radius = static_cast<float>(std::min(
        double(settings.maximumBlurPixels), angle * settings.pixelsPerRadianPerSecond));
    if (radius < minimumBlurRadius) return {};
    return Blur{static_cast<float>(horizontal / screenLength), static_cast<float>(vertical / screenLength), radius};
}

void CameraMotionBlur::reset(bool session) {
    std::lock_guard lock(mutex);
    if (session) active = false;
    error.clear();
    clearLocked();
}

void CameraMotionBlur::failed(const Error& failure) {
    std::lock_guard lock(mutex);
    active = false;
    error = failure.what();
    clearLocked();
}

void CameraMotionBlur::clearLocked() {
    previous.reset();
}

}
