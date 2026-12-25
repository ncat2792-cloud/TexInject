#include "MovementTrail.h"
#include "services/StyleFields.h"

namespace infinite::game {
namespace {
constexpr double minimumDistanceSquared = 0.0025;
constexpr uint32_t alphaMaximum = 255;
constexpr unsigned alphaShift = 24;

double squaredDistance(const std::array<double, 3>& first, const std::array<double, 3>& second) {
    const double x = first[0] - second[0];
    const double y = first[1] - second[1];
    const double z = first[2] - second[2];
    return x * x + y * y + z * z;
}
}

Json MovementTrail::schema() {
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    style::addIntegerField(*fields, "lineWidth", "尾迹线宽", style::minLineWidth, style::maxLineWidth, 2, "px");
    style::addIntegerField(*fields, "glowPercent", "外发光强度", style::minGlowPercent,
        style::maxGlowPercent, style::defaultGlowPercent, "%");
    style::addColorField(*fields, "color", "尾迹颜色", style::defaultRgb);
    return fields;
}

Json MovementTrail::statusLocked(bool ready) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", active);
    cJSON_AddNumberToObject(result.get(), "points", samples.size());
    cJSON_AddNumberToObject(result.get(), "lineWidth", lineWidthValue);
    cJSON_AddNumberToObject(result.get(), "glowPercent", glowPercent);
    setString(result.get(), "color", style::formatHexRgb(rgb));
    setString(result.get(), "reason", error);
    return result;
}

Json MovementTrail::status(bool ready) const {
    std::lock_guard lock(mutex);
    return statusLocked(ready);
}

Json MovementTrail::toggle(bool ready) {
    std::lock_guard lock(mutex);
    active = !active;
    error.clear();
    if (!active) clearLocked();
    return statusLocked(ready);
}

Json MovementTrail::setEnabled(bool ready, bool enabled) {
    std::lock_guard lock(mutex);
    active = enabled;
    error.clear();
    if (!active) clearLocked();
    return statusLocked(ready);
}

Json MovementTrail::configure(bool ready, const cJSON& request) {
    std::lock_guard lock(mutex);
    style::applyPatch(request, rgb, glowPercent, &lineWidthValue);
    return statusLocked(ready);
}

float MovementTrail::glowIntensity() const {
    std::lock_guard lock(mutex);
    return static_cast<float>(glowPercent) / 100.0f;
}

bool MovementTrail::enabled() const {
    std::lock_guard lock(mutex);
    return active;
}

void MovementTrail::reset(bool session) {
    std::lock_guard lock(mutex);
    if (session) active = false;
    error.clear();
    clearLocked();
}

void MovementTrail::leave() {
    std::lock_guard lock(mutex);
    clearLocked();
}

void MovementTrail::observe(uint64_t world, uint64_t life, std::array<double, 3> position,
                            Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!active) return;
    if (revision != world || actorLife != life) {
        clearLocked();
        revision = world;
        actorLife = life;
    }
    while (!samples.empty() && now - samples.front().time >= lifetime) samples.pop_front();
    if (!samples.empty() && now - samples.back().time < sampleInterval) return;
    if (!samples.empty() && squaredDistance(samples.back().position, position) < minimumDistanceSquared) return;
    samples.push_back({position, now});
}

void MovementTrail::append(uint64_t world, Clock::time_point now,
                           std::vector<render::Primitive>& output) const {
    std::lock_guard lock(mutex);
    if (!active || revision != world || samples.size() < 2) return;
    const uint32_t trailRgb = rgb & 0x00ffffffU;
    const float width = static_cast<float>(lineWidthValue);
    for (size_t index = 1; index < samples.size(); ++index) {
        const Sample& first = samples[index - 1];
        const Sample& second = samples[index];
        const Clock::duration age = now - second.time;
        if (age < Clock::duration::zero() || age >= lifetime) continue;
        const double ageSeconds = std::chrono::duration<double>(age).count();
        const double lifetimeSeconds = std::chrono::duration<double>(lifetime).count();
        const uint32_t alpha = static_cast<uint32_t>(alphaMaximum * (1.0 - ageSeconds / lifetimeSeconds));
        const uint32_t color = (alpha << alphaShift) | trailRgb;
        output.push_back({{first.position[0], first.position[1], first.position[2],
            second.position[0], second.position[1], second.position[2], 0, 0, 0}, color, width, false});
    }
}

void MovementTrail::failed(const Error& failure) {
    std::lock_guard lock(mutex);
    active = false;
    error = failure.what();
    clearLocked();
}

void MovementTrail::clearLocked() {
    revision = 0;
    actorLife = 0;
    samples.clear();
}

}
