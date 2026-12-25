#include "WeaponTrail.h"
#include "StyleFields.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <numbers>

namespace infinite {
namespace {

constexpr std::chrono::milliseconds hitLifetime{220};
constexpr std::chrono::milliseconds slashLifetime{340};
constexpr size_t maximumTrails = 32;
constexpr size_t maximumSlashes = 16;
constexpr size_t arcPoints = 7;
constexpr size_t slashSegments = 16;
constexpr unsigned alphaShift = 24;
constexpr uint32_t maximumAlpha = 255;

struct SlashArcPose {
    double startAngle;
    double endAngle;
    double tiltRadians;
    double radius;
    double ribbonWidth;
    double forwardDist;
    double centerRight;
    double centerUp;
};

SlashArcPose poseForStyle(int style, bool firstPerson) {
    const double scale = firstPerson ? 1.0 : 1.35;
    const double dist = firstPerson ? 0.96 : 0.95;
    switch (style % 3) {
    case 0: // Upper-right to lower-left diagonal sword cleave aligned with 1st-person swing.
        return {-0.96, 0.98, -0.38, 0.78 * scale, 0.26 * scale, dist, 0.08 * scale, -0.12 * scale};
    case 1: // Right-to-left sweeping counter-slash.
        return {-0.92, 0.94, 0.26, 0.74 * scale, 0.24 * scale, dist, 0.06 * scale, -0.08 * scale};
    default: // Steep downward cleave.
        return {-0.98, 0.94, -0.70, 0.80 * scale, 0.26 * scale, dist, 0.10 * scale, -0.10 * scale};
    }
}

std::array<double, 3> slashPoint(const std::array<double, 3>& origin, const std::array<double, 3>& right,
    const std::array<double, 3>& up, const std::array<double, 3>& forward,
    const SlashArcPose& pose, double t, double radialOffset) {
    const double angle = pose.startAngle + (pose.endAngle - pose.startAngle) * t;
    const double r = pose.radius + radialOffset;
    // Sweep right (+x) -> left (-x) across the screen with curved depth bulge in front.
    const double localX = -std::sin(angle) * r;
    const double localY = (std::cos(angle) - 0.52) * r * 0.62;
    const double cosT = std::cos(pose.tiltRadians);
    const double sinT = std::sin(pose.tiltRadians);
    const double rx = localX * cosT - localY * sinT + pose.centerRight;
    const double ry = localX * sinT + localY * cosT + pose.centerUp;
    const double rz = pose.forwardDist + (std::cos(angle) - 0.5) * 0.28;
    return {
        origin[0] + right[0] * rx + up[0] * ry + forward[0] * rz,
        origin[1] + right[1] * rx + up[1] * ry + forward[1] * rz,
        origin[2] + right[2] * rx + up[2] * ry + forward[2] * rz
    };
}

void emitSlashRibbon(const std::array<double, 3>& origin, const std::array<double, 3>& right,
    const std::array<double, 3>& up, const std::array<double, 3>& forward,
    int style, bool firstPerson, double progress, uint32_t trailRgb, float baseWidth,
    std::vector<render::Primitive>& ribbonOut, std::vector<render::Primitive>& glowOut) {
    const double headPhase = std::clamp(progress / 0.50, 0.0, 1.0);
    const double head = 1.0 - (1.0 - headPhase) * (1.0 - headPhase);
    const double tailPhase = std::clamp((progress - 0.14) / 0.86, 0.0, 1.0);
    const double tail = tailPhase * tailPhase;
    if (head - tail < 0.03) return;

    const double fade = std::clamp(1.0 - progress * progress, 0.0, 1.0);
    const SlashArcPose pose = poseForStyle(style, firstPerson);
    std::array<std::array<double, 3>, slashSegments + 1> outer{};
    std::array<std::array<double, 3>, slashSegments + 1> inner{};
    std::array<double, slashSegments + 1> along{};

    for (size_t i = 0; i <= slashSegments; ++i) {
        const double u = static_cast<double>(i) / static_cast<double>(slashSegments);
        const double t = tail + (head - tail) * u;
        const double profile = std::pow(std::sin(u * std::numbers::pi), 0.72);
        const double width = pose.ribbonWidth * profile * (0.45 + 0.55 * fade);
        outer[i] = slashPoint(origin, right, up, forward, pose, t, 0.0);
        inner[i] = slashPoint(origin, right, up, forward, pose, t, -width);
        along[i] = u;
    }

    for (size_t i = 1; i <= slashSegments; ++i) {
        const double uMid = 0.5 * (along[i - 1] + along[i]);
        const double taper = std::sin(uMid * std::numbers::pi);
        const double headBoost = 0.35 + 0.65 * uMid;
        const uint32_t ribbonAlpha = static_cast<uint32_t>(
            std::clamp(maximumAlpha * 0.76 * fade * taper * headBoost, 0.0, 255.0));
        if (ribbonAlpha > 4U) {
            const uint32_t ribbonColor = (ribbonAlpha << alphaShift) | trailRgb;
            ribbonOut.push_back({{
                outer[i - 1][0], outer[i - 1][1], outer[i - 1][2],
                outer[i][0], outer[i][1], outer[i][2],
                inner[i][0], inner[i][1], inner[i][2]}, ribbonColor, 1.0f, true});
            ribbonOut.push_back({{
                outer[i - 1][0], outer[i - 1][1], outer[i - 1][2],
                inner[i][0], inner[i][1], inner[i][2],
                inner[i - 1][0], inner[i - 1][1], inner[i - 1][2]}, ribbonColor, 1.0f, true});
        }
        const uint32_t edgeAlpha = static_cast<uint32_t>(
            std::clamp(maximumAlpha * fade * (0.45 + 0.55 * uMid) * (0.55 + 0.45 * taper), 0.0, 255.0));
        if (edgeAlpha > 4U) {
            const float edgeWidth = std::max(1.5f, baseWidth * static_cast<float>(0.85 + 1.10 * taper * uMid));
            glowOut.push_back({{
                outer[i - 1][0], outer[i - 1][1], outer[i - 1][2],
                outer[i][0], outer[i][1], outer[i][2], 0, 0, 0},
                (edgeAlpha << alphaShift) | trailRgb, edgeWidth, false});
            const uint32_t innerAlpha = edgeAlpha / 2U;
            if (innerAlpha > 4U) {
                glowOut.push_back({{
                    inner[i - 1][0], inner[i - 1][1], inner[i - 1][2],
                    inner[i][0], inner[i][1], inner[i][2], 0, 0, 0},
                    (innerAlpha << alphaShift) | trailRgb, std::max(1.0f, edgeWidth * 0.45f), false});
            }
        }
    }
}

} // namespace

Json WeaponTrail::schema() {
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    style::addIntegerField(*fields, "lineWidth", "光迹线宽", style::minLineWidth, style::maxLineWidth, 3, "px");
    style::addIntegerField(*fields, "glowPercent", "外发光强度", style::minGlowPercent,
        style::maxGlowPercent, style::defaultGlowPercent, "%");
    style::addColorField(*fields, "color", "光迹颜色", style::defaultRgb);
    return fields;
}

Json WeaponTrail::statusLocked(bool ready) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", active);
    cJSON_AddNumberToObject(result.get(), "trails", trails.size() + slashes.size());
    cJSON_AddNumberToObject(result.get(), "lineWidth", lineWidthValue);
    cJSON_AddNumberToObject(result.get(), "glowPercent", glowPercent);
    setString(result.get(), "color", style::formatHexRgb(rgb));
    setString(result.get(), "reason", error);
    return result;
}

Json WeaponTrail::status(bool ready) const {
    std::lock_guard lock(mutex);
    return statusLocked(ready);
}

Json WeaponTrail::toggle(bool ready) {
    std::lock_guard lock(mutex);
    active = !active;
    error.clear();
    if (!active) clearLocked();
    return statusLocked(ready);
}

Json WeaponTrail::setEnabled(bool ready, bool enabled) {
    std::lock_guard lock(mutex);
    active = enabled;
    error.clear();
    if (!active) clearLocked();
    return statusLocked(ready);
}

Json WeaponTrail::configure(bool ready, const cJSON& request) {
    std::lock_guard lock(mutex);
    style::applyPatch(request, rgb, glowPercent, &lineWidthValue);
    return statusLocked(ready);
}

float WeaponTrail::glowIntensity() const {
    std::lock_guard lock(mutex);
    return static_cast<float>(glowPercent) / 100.0f;
}

bool WeaponTrail::enabled() const {
    std::lock_guard lock(mutex);
    return active;
}

void WeaponTrail::reset(bool session) {
    std::lock_guard lock(mutex);
    if (session) active = false;
    error.clear();
    clearLocked();
}

void WeaponTrail::leave() {
    std::lock_guard lock(mutex);
    clearLocked();
}

void WeaponTrail::observe(uint64_t world, std::array<double, 3> point, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!active) return;
    if (revision != world) {
        clearLocked();
        revision = world;
    }
    std::erase_if(trails, [now](const Trail& trail) { return now - trail.born >= hitLifetime; });
    if (trails.size() == maximumTrails) trails.pop_front();
    trails.push_back({point, now});
}

void WeaponTrail::observeSwing(uint64_t world, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!active) return;
    if (revision != world) {
        clearLocked();
        revision = world;
    }
    std::erase_if(slashes, [now](const SwingSlash& s) { return now - s.born >= slashLifetime; });
    if (slashes.size() == maximumSlashes) slashes.pop_front();
    slashes.push_back({true, slashSequence++, {}, {}, {}, {}, now});
}

void WeaponTrail::observeWorldSwing(uint64_t world, std::array<double, 3> origin,
    std::array<float, 3> right, std::array<float, 3> up, std::array<float, 3> forward,
    Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!active) return;
    if (revision != world) {
        clearLocked();
        revision = world;
    }
    std::erase_if(slashes, [now](const SwingSlash& s) { return now - s.born >= slashLifetime; });
    if (slashes.size() == maximumSlashes) slashes.pop_front();
    slashes.push_back({false, slashSequence++, origin,
        {right[0], right[1], right[2]}, {up[0], up[1], up[2]}, {forward[0], forward[1], forward[2]}, now});
}

std::array<double, 3> WeaponTrail::axis(const std::array<float, 16>& matrix, size_t row) {
    const std::array<double, 3> value{matrix[row], matrix[row + 4], matrix[row + 8]};
    const double length = std::hypot(value[0], value[1], value[2]);
    assert(length > 0);
    return {value[0] / length, value[1] / length, value[2] / length};
}

void WeaponTrail::append(uint64_t world, const std::array<float, 16>& matrix, Clock::time_point now,
    std::vector<render::Primitive>& output) const {
    std::lock_guard lock(mutex);
    if (!active || revision != world) return;
    const std::array<double, 3> right = axis(matrix, 0);
    const std::array<double, 3> up = axis(matrix, 1);
    const uint32_t trailRgb = rgb & 0x00ffffffU;
    const float baseWidth = static_cast<float>(lineWidthValue);
    for (const Trail& trail : trails) {
        const Clock::duration age = now - trail.born;
        if (age < Clock::duration::zero() || age >= hitLifetime) continue;
        const double progress = std::chrono::duration<double>(age).count() /
            std::chrono::duration<double>(hitLifetime).count();
        const uint32_t alpha = static_cast<uint32_t>(maximumAlpha * (1.0 - progress));
        const uint32_t color = (alpha << alphaShift) | trailRgb;
        const double radius = 0.56 + progress * 0.30;
        const float width = std::max(0.8f, baseWidth * static_cast<float>(1.0 - progress * 0.45));
        std::array<std::array<double, 3>, arcPoints> points{};
        for (size_t index = 0; index < arcPoints; ++index) {
            const double position = static_cast<double>(index) / static_cast<double>(arcPoints - 1);
            const double angle = -1.0 + 2.0 * position + progress * 0.18;
            const double horizontal = std::sin(angle) * radius;
            const double vertical = (std::cos(angle) - 0.55) * radius;
            points[index] = {
                trail.point[0] + right[0] * horizontal + up[0] * vertical,
                trail.point[1] + right[1] * horizontal + up[1] * vertical,
                trail.point[2] + right[2] * horizontal + up[2] * vertical};
        }
        for (size_t index = 1; index < arcPoints; ++index) {
            const auto& first = points[index - 1];
            const auto& second = points[index];
            output.push_back({{first[0], first[1], first[2], second[0], second[1], second[2], 0, 0, 0},
                color, width, false});
        }
    }
}

void WeaponTrail::appendRender(uint64_t world, const std::array<float, 3>& eye,
    const std::array<float, 3>& right, const std::array<float, 3>& up,
    const std::array<float, 3>& forward, Clock::time_point now,
    std::vector<render::Primitive>& firstPersonRibbon, std::vector<render::Primitive>& firstPersonGlow,
    std::vector<render::Primitive>& worldRibbon, std::vector<render::Primitive>& worldGlow) const {
    std::lock_guard lock(mutex);
    if (!active || revision != world) return;
    const uint32_t trailRgb = rgb & 0x00ffffffU;
    const float baseWidth = static_cast<float>(lineWidthValue);
    const std::array<double, 3> eyeD{eye[0], eye[1], eye[2]};
    const std::array<double, 3> rightD{right[0], right[1], right[2]};
    const std::array<double, 3> upD{up[0], up[1], up[2]};
    const std::array<double, 3> fwdD{forward[0], forward[1], forward[2]};

    for (const SwingSlash& slash : slashes) {
        const Clock::duration age = now - slash.born;
        if (age < Clock::duration::zero() || age >= slashLifetime) continue;
        const double progress = std::chrono::duration<double>(age).count() /
            std::chrono::duration<double>(slashLifetime).count();
        if (slash.firstPerson) {
            emitSlashRibbon(eyeD, rightD, upD, fwdD, slash.style, true, progress, trailRgb, baseWidth,
                firstPersonRibbon, firstPersonGlow);
        } else {
            emitSlashRibbon(slash.origin, slash.right, slash.up, slash.forward, slash.style, false,
                progress, trailRgb, baseWidth, worldRibbon, worldGlow);
        }
    }

    for (const Trail& trail : trails) {
        const Clock::duration age = now - trail.born;
        if (age < Clock::duration::zero() || age >= hitLifetime) continue;
        const double progress = std::chrono::duration<double>(age).count() /
            std::chrono::duration<double>(hitLifetime).count();
        const std::array<double, 3> impactOrigin{trail.point[0], trail.point[1] + 0.95, trail.point[2]};
        emitSlashRibbon(impactOrigin, rightD, upD, fwdD, 0, false, progress, trailRgb, baseWidth,
            worldRibbon, worldGlow);
    }
}

void WeaponTrail::failed(const Error& failure) {
    std::lock_guard lock(mutex);
    active = false;
    error = failure.what();
    clearLocked();
}

void WeaponTrail::clearLocked() {
    revision = 0;
    trails.clear();
    slashes.clear();
}

}
