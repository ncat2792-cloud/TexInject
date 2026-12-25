#include "HeartTrail.h"
#include <cassert>
#include <cmath>

namespace infinite {
namespace {
using Point = std::array<double, 3>;
using Milliseconds = std::chrono::milliseconds;

double spread(uint32_t& seed) {
    constexpr uint32_t multiplier = 1664525, increment = 1013904223, scale = 1U << 24;
    seed = seed * multiplier + increment;
    const double unit = static_cast<double>(seed >> 8) / scale;
    return (unit - 0.5) * 0.36;
}

void drawHeart(const Point& center, const Point& right, const Point& up, float size, uint32_t color,
               std::vector<render::Primitive>& output) {
    constexpr std::array<std::array<float, 2>, 10> outline{{
        {0, -1}, {-0.84f, -0.21f}, {-1, 0.22f}, {-0.81f, 0.72f}, {-0.42f, 0.86f},
        {0, 0.48f}, {0.42f, 0.86f}, {0.81f, 0.72f}, {1, 0.22f}, {0.84f, -0.21f}
    }};
    std::array<Point, outline.size()> points;
    for (size_t index = 0; index < points.size(); ++index) {
        const double horizontal = size * outline[index][0];
        const double vertical = size * outline[index][1];
        for (size_t axis = 0; axis < center.size(); ++axis)
            points[index][axis] = center[axis] + right[axis] * horizontal + up[axis] * vertical;
    }
    for (size_t index = 0; index < points.size(); ++index) {
        const Point& a = points[index];
        const Point& b = points[(index + 1) % points.size()];
        output.push_back({{center[0], center[1], center[2], a[0], a[1], a[2], b[0], b[1], b[2]}, color, 1, true});
    }
}

Point cameraAxis(const std::array<float, 16>& matrix, size_t row) {
    const Point axis{matrix[row], matrix[row + 4], matrix[row + 8]};
    const double length = std::hypot(axis[0], axis[1], axis[2]);
    assert(length > 0);
    return {axis[0] / length, axis[1] / length, axis[2] / length};
}
}

void HeartTrail::setEnabled(bool enabled) {
    std::lock_guard lock(mutex);
    if (active == enabled) return;
    active = enabled;
    particles.clear();
    error.clear();
}

void HeartTrail::leave() {
    std::lock_guard lock(mutex);
    particles.clear();
    actor = nullptr;
}

Json HeartTrail::status(bool ready) const {
    std::lock_guard lock(mutex);
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", active);
    cJSON_AddNumberToObject(result.get(), interval.key, settings.interval.count());
    cJSON_AddNumberToObject(result.get(), lifetime.key, settings.lifetime.count());
    cJSON_AddNumberToObject(result.get(), size.key, settings.sizePercent);
    cJSON_AddNumberToObject(result.get(), rise.key, settings.risePercent);
    setString(result.get(), "reason", error);
    return result;
}

Json HeartTrail::schema() {
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    for (const Field& field : {interval, lifetime, size, rise}) {
        cJSON* entry = cJSON_CreateObject();
        cJSON_AddItemToArray(fields.get(), entry);
        setString(entry, "key", field.key);
        setString(entry, "label", field.label);
        setString(entry, "unit", field.unit);
        setString(entry, "type", "integer");
        cJSON_AddNumberToObject(entry, "min", field.minimum);
        cJSON_AddNumberToObject(entry, "max", field.maximum);
        cJSON_AddNumberToObject(entry, "default", field.initial);
    }
    return fields;
}

int HeartTrail::setting(const cJSON& request, const Field& field) {
    const int64_t value = integerField(&request, field.key);
    if (value < field.minimum || value > field.maximum)
        throw Error("invalid_argument", std::string(field.label) + " 范围为 " +
                    std::to_string(field.minimum) + "–" + std::to_string(field.maximum));
    return static_cast<int>(value);
}

void HeartTrail::configure(const cJSON& request) {
    const Settings next{Milliseconds(setting(request, interval)), Milliseconds(setting(request, lifetime)),
                        setting(request, size), setting(request, rise)};
    std::lock_guard lock(mutex);
    settings = next;
}

void HeartTrail::observe(uint64_t world, const void* player, Point feet, Clock::time_point now) {
    assert(player);
    std::lock_guard lock(mutex);
    if (!active) return;
    if (revision != world || actor != player) {
        particles.clear();
        revision = world;
        actor = player;
    }
    if (!particles.empty() && now - particles.back().born < settings.interval) return;
    std::erase_if(particles, [now](const Particle& particle) { return now - particle.born >= particle.lifetime; });
    constexpr double height = 0.15;
    constexpr float radius = 0.10f, speed = 0.38f, percent = 100.0f;
    feet[0] += spread(seed);
    feet[1] += height;
    feet[2] += spread(seed);
    particles.push_back({feet, now, settings.lifetime, radius * settings.sizePercent / percent,
                         speed * settings.risePercent / percent});
}

void HeartTrail::append(uint64_t world, const std::array<float, 16>& matrix, Clock::time_point now,
                        std::vector<render::Primitive>& output) const {
    std::lock_guard lock(mutex);
    if (world != revision || particles.empty()) return;
    const Point right = cameraAxis(matrix, 0);
    const Point up = cameraAxis(matrix, 1);
    for (const Particle& particle : particles) {
        const Clock::duration age = now - particle.born;
        if (age < Clock::duration::zero() || age >= particle.lifetime) continue;
        const double seconds = std::chrono::duration<double>(age).count();
        const double lifetime = std::chrono::duration<double>(particle.lifetime).count();
        constexpr uint32_t rose = 0x00ff477b, maxAlpha = 255;
        constexpr unsigned alphaShift = 24;
        const uint32_t alpha = static_cast<uint32_t>(maxAlpha * (1 - seconds / lifetime));
        Point center = particle.position;
        center[1] += particle.rise * seconds;
        drawHeart(center, right, up, particle.size, (alpha << alphaShift) | rose, output);
    }
}

void HeartTrail::failed(const Error& failure) {
    std::lock_guard lock(mutex);
    active = false;
    particles.clear();
    error = failure.what();
}

}
