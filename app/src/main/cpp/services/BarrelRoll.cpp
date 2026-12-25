#include "BarrelRoll.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <numbers>

namespace infinite {
namespace {
constexpr double percentScale = 100.0;
constexpr double referenceRighting = 50.0;
constexpr double referenceBanking = 20.0;
constexpr double minimumMovement = 0.02;
constexpr double maximumSampleJump = 12.0;
constexpr double fullBankSpeed = 1.5;
constexpr double maximumFrameGapSeconds = 0.5;
constexpr double velocityExpirySeconds = 0.25;
constexpr double bankMaximum = 50.0;
constexpr double bankMaximumRadians = bankMaximum * std::numbers::pi / 180.0;
constexpr float springActiveFreq = 32.0f;
constexpr float springReturnFreq = 22.0f;
constexpr float springMaxReturnSeconds = 0.35f;
}

Json BarrelRoll::schema() {
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    for (const Field& field : {banking, righting, sensitivity, smoothing}) {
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
    cJSON* submerged = cJSON_CreateObject();
    cJSON_AddItemToArray(fields.get(), submerged);
    setString(submerged, "key", "submergedDisable");
    setString(submerged, "label", "入水暂停倾斜");
    setString(submerged, "type", "boolean");
    cJSON_AddBoolToObject(submerged, "default", true);
    return fields;
}

int BarrelRoll::setting(const cJSON& request, const Field& field) {
    const int64_t value = integerField(&request, field.key);
    if (value < field.minimum || value > field.maximum)
        throw Error("invalid_argument", std::string(field.label) + " 超出允许范围");
    return static_cast<int>(value);
}

Json BarrelRoll::status(bool ready) const {
    std::lock_guard lock(mutex);
    return statusLocked(ready);
}

Json BarrelRoll::statusLocked(bool ready) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", enabled);
    cJSON_AddNumberToObject(result.get(), banking.key, settings.bankingStrength);
    cJSON_AddNumberToObject(result.get(), righting.key, settings.rightingStrength);
    cJSON_AddNumberToObject(result.get(), sensitivity.key, settings.sensitivityPercent);
    cJSON_AddNumberToObject(result.get(), smoothing.key, settings.smoothingMs);
    cJSON_AddBoolToObject(result.get(), "submergedDisable", settings.submergedDisable);
    cJSON_AddNumberToObject(result.get(), "angleDegrees", rollDegrees);
    setString(result.get(), "reason", error);
    return result;
}

Json BarrelRoll::toggle(bool ready) {
    std::lock_guard lock(mutex);
    if (!enabled && !ready) throw Error("feature_unavailable", "鞘翅视角需要游戏更新、世界和相机入口");
    enabled = !enabled;
    if (enabled) error.clear();
    else clearLocked(revision);
    return statusLocked(ready);
}

Json BarrelRoll::setEnabled(bool ready, bool next) {
    if (next && !ready) throw Error("feature_unavailable", "鞘翅视角需要游戏更新、世界和相机入口");
    std::lock_guard lock(mutex);
    enabled = next;
    if (enabled) error.clear();
    else clearLocked(revision);
    return statusLocked(ready);
}

void BarrelRoll::configure(const cJSON& request) {
    const cJSON* submerged = cJSON_GetObjectItemCaseSensitive(&request, "submergedDisable");
    if (!cJSON_IsBool(submerged)) throw Error("invalid_argument", "submergedDisable 必须为布尔值");
    const Settings next{setting(request, banking), setting(request, righting), setting(request, sensitivity),
        setting(request, smoothing), cJSON_IsTrue(submerged) != 0};
    std::lock_guard lock(mutex);
    settings = next;
}

void BarrelRoll::clearLocked(uint64_t world) {
    revision = world;
    hasPosition = false;
    hasVelocity = false;
    flightActive = false;
    lastX = 0;
    lastZ = 0;
    velX = 0;
    velZ = 0;
    rollDegrees = 0;
    spring = {};
    updated = {};
    lastMoveTime = {};
}

void BarrelRoll::observeFlight(uint64_t world, bool gliding, bool submerged, double x, double z,
    double yawRadians, Clock::time_point now) {
    if (!std::isfinite(x) || !std::isfinite(z) || !std::isfinite(yawRadians)) return;
    std::lock_guard lock(mutex);
    if (!enabled) return;
    if (revision != world) clearLocked(world);
    const bool flying = gliding && !(settings.submergedDisable && submerged);
    flightActive = flying;
    if (!flying) {
        hasPosition = false;
        hasVelocity = false;
        velX = 0;
        velZ = 0;
        rollDegrees = 0;
        updated = now;
        return;
    }
    const double seconds = hasPosition ? std::chrono::duration<double>(now - updated).count() : 0.0;
    if (!hasPosition || seconds > maximumFrameGapSeconds) {
        lastX = x;
        lastZ = z;
        hasPosition = true;
        hasVelocity = false;
        velX = 0;
        velZ = 0;
        if (seconds > maximumFrameGapSeconds) rollDegrees = 0;
        updated = now;
        return;
    }
    if (seconds <= 0.0) return;
    const double dx = x - lastX;
    const double dz = z - lastZ;
    const double step = std::hypot(dx, dz);
    lastX = x;
    lastZ = z;
    updated = now;
    if (step > maximumSampleJump) {
        hasVelocity = false;
        velX = 0;
        velZ = 0;
        rollDegrees = 0;
        return;
    }
    if (step >= minimumMovement) {
        velX = dx / seconds;
        velZ = dz / seconds;
        hasVelocity = true;
        lastMoveTime = now;
    } else if (hasVelocity && std::chrono::duration<double>(now - lastMoveTime).count() > velocityExpirySeconds) {
        hasVelocity = false;
        velX = 0;
        velZ = 0;
    }
    // Match the player entity's elytra glide bank angle: signed angle between horizontal velocity and look vector.
    double targetRad = 0.0;
    if (hasVelocity) {
        const double speed = std::hypot(velX, velZ);
        const double lookX = -std::sin(yawRadians);
        const double lookZ = std::cos(yawRadians);
        const double cross = velX * lookZ - velZ * lookX;
        const double dot = velX * lookX + velZ * lookZ;
        const double entityRollRad = std::atan2(-cross, dot);
        const double speedScale = std::clamp(speed / fullBankSpeed, 0.0, 1.0);
        const double strength = static_cast<double>(settings.bankingStrength) / referenceBanking;
        const double sensitivityScale = static_cast<double>(settings.sensitivityPercent) / percentScale;
        targetRad = std::clamp(entityRollRad * speedScale * strength * sensitivityScale,
            -bankMaximumRadians, bankMaximumRadians);
    }
    const double baseTau = static_cast<double>(settings.smoothingMs) / 1000.0;
    const double tau = targetRad == 0.0 ? baseTau * referenceRighting / settings.rightingStrength : baseTau;
    double currentRad = rollDegrees * (std::numbers::pi / 180.0);
    currentRad += (targetRad - currentRad) * (1.0 - std::exp(-seconds / tau));
    currentRad = std::clamp(currentRad, -bankMaximumRadians, bankMaximumRadians);
    if (targetRad == 0.0 && std::fabs(currentRad) < 0.0001) currentRad = 0.0;
    rollDegrees = currentRad * (180.0 / std::numbers::pi);
}

float BarrelRoll::presentRoll(uint64_t world, Clock::time_point now) {
    constexpr std::chrono::milliseconds sampleExpiry{300};
    std::lock_guard lock(mutex);
    if (!enabled || revision != world || updated == Clock::time_point{} || now - updated > sampleExpiry) {
        spring = {};
        return 0.0f;
    }
    if (spring.world != world) {
        spring = {};
        spring.world = world;
    }
    float dt = spring.hasTime ? std::chrono::duration<float>(now - spring.lastTime).count() : 0.0166667f;
    if (dt < 0.0f || dt > 0.25f) {
        spring = {};
        spring.world = world;
        dt = 0.0166667f;
    }
    spring.lastTime = now;
    spring.hasTime = true;
    if (dt == 0.0f) return spring.roll;

    const float limit = static_cast<float>(bankMaximumRadians);
    const float target = flightActive
        ? std::clamp(static_cast<float>(rollDegrees * (std::numbers::pi / 180.0)), -limit, limit) : 0.0f;
    spring.returnTime = flightActive ? 0.0f : spring.returnTime + dt;
    if (!flightActive && spring.returnTime >= springMaxReturnSeconds) {
        spring.roll = 0.0f;
        spring.velocity = 0.0f;
        return 0.0f;
    }
    const float freq = flightActive ? springActiveFreq : springReturnFreq;
    const float error = spring.roll - target;
    const float coeff = spring.velocity + freq * error;
    const float decay = std::exp(-freq * dt);
    float next = target + (error + coeff * dt) * decay;
    float nextVel = (spring.velocity - freq * coeff * dt) * decay;
    if (!std::isfinite(next) || !std::isfinite(nextVel)) {
        spring.roll = 0.0f;
        spring.velocity = 0.0f;
        return 0.0f;
    }
    if (error != 0.0f && ((error < 0.0f && next > target) || (error > 0.0f && next < target))) {
        next = target;
        nextVel = 0.0f;
    }
    next = std::clamp(next, -limit, limit);
    if ((next >= limit && nextVel > 0.0f) || (next <= -limit && nextVel < 0.0f)) nextVel = 0.0f;
    if (!flightActive && std::fabs(next) < 0.0001f && std::fabs(nextVel) < 0.0001f) {
        next = 0.0f;
        nextVel = 0.0f;
    }
    spring.roll = next;
    spring.velocity = nextVel;
    return spring.roll;
}

std::optional<float> BarrelRoll::angle(uint64_t world, Clock::time_point now) const {
    constexpr std::chrono::milliseconds sampleExpiry{650};
    std::lock_guard lock(mutex);
    if (!enabled || revision != world || now - updated > sampleExpiry) return std::nullopt;
    constexpr double degreesToRadians = std::numbers::pi / 180.0;
    return static_cast<float>(rollDegrees * degreesToRadians);
}

void BarrelRoll::reset(bool session) {
    std::lock_guard lock(mutex);
    if (session) {
        enabled = false;
        error.clear();
    }
    clearLocked(0);
}

void BarrelRoll::fail(const Error& failure) {
    std::lock_guard lock(mutex);
    error = failure.what();
}

bool BarrelRoll::active() const {
    std::lock_guard lock(mutex);
    return enabled;
}

}
