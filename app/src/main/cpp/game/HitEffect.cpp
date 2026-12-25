#include "HitEffect.h"
#include "Startup.h"
#include "services/StyleFields.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace infinite::game {
namespace {

constexpr std::chrono::milliseconds lifetime{700};
constexpr double boltHeight = 11.0;
constexpr double strikeStrength = 1.25;
constexpr double twoPi = 2.0 * std::numbers::pi;

using Vec3 = std::array<double, 3>;

Vec3 add3(const Vec3& a, const Vec3& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
Vec3 sub3(const Vec3& a, const Vec3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Vec3 cross3(const Vec3& a, const Vec3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

uint32_t packArgb(double r, double g, double b, double alpha) {
    const auto byte = [](double v) -> uint32_t {
        return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0));
    };
    return (byte(alpha) << 24U) | (byte(r) << 16U) | (byte(g) << 8U) | byte(b);
}

void appendTri(const Vec3& a, const Vec3& b, const Vec3& c, uint32_t color,
               std::vector<render::Primitive>& output) {
    output.push_back({{a[0], a[1], a[2], b[0], b[1], b[2], c[0], c[1], c[2]}, color, 1.0f, true});
}

void appendCameraRibbon(const Vec3& a, const Vec3& b, const Vec3& eye, double halfWidth,
                        uint32_t color, std::vector<render::Primitive>& output) {
    const Vec3 dir = sub3(b, a);
    const Vec3 mid{(a[0] + b[0]) * 0.5, (a[1] + b[1]) * 0.5, (a[2] + b[2]) * 0.5};
    const Vec3 toEye = sub3(eye, mid);
    Vec3 side = cross3(dir, toEye);
    const double len = std::hypot(side[0], side[1], side[2]);
    if (len < 1e-6) return;
    const double scale = halfWidth / len;
    side = {side[0] * scale, side[1] * scale, side[2] * scale};
    const Vec3 a0 = sub3(a, side), a1 = add3(a, side);
    const Vec3 b0 = sub3(b, side), b1 = add3(b, side);
    appendTri(a0, a1, b1, color, output);
    appendTri(a0, b1, b0, color, output);
}

} // namespace

Json HitEffect::schema() {
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    style::addIntegerField(*fields, "lineWidth", "线条宽度", style::minLineWidth, style::maxLineWidth, 3, "px");
    style::addIntegerField(*fields, "glowPercent", "外发光强度", style::minGlowPercent,
        style::maxGlowPercent, style::defaultGlowPercent, "%");
    style::addColorField(*fields, "color", "闪电颜色", style::defaultRgb);
    return fields;
}

Json HitEffect::statusLocked(bool ready) const {
    bool anyLive = false;
    for (const Strike& s : strikes) {
        if (s.world != 0) { anyLive = true; break; }
    }
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", active);
    cJSON_AddBoolToObject(result.get(), "active", anyLive);
    cJSON_AddNumberToObject(result.get(), "lineWidth", lineWidthValue);
    cJSON_AddNumberToObject(result.get(), "glowPercent", glowPercent);
    setString(result.get(), "color", style::formatHexRgb(rgb));
    setString(result.get(), "reason", error);
    return result;
}

Json HitEffect::status(bool ready) const {
    std::lock_guard lock(mutex);
    return statusLocked(ready);
}

Json HitEffect::toggle(bool ready) {
    std::lock_guard lock(mutex);
    active = !active;
    error.clear();
    if (!active) clearLocked();
    return statusLocked(ready);
}

Json HitEffect::setEnabled(bool ready, bool enabled) {
    std::lock_guard lock(mutex);
    active = enabled;
    error.clear();
    if (!active) clearLocked();
    return statusLocked(ready);
}

Json HitEffect::configure(bool ready, const cJSON& request) {
    std::lock_guard lock(mutex);
    style::applyPatch(request, rgb, glowPercent, &lineWidthValue);
    return statusLocked(ready);
}

float HitEffect::glowIntensity() const {
    std::lock_guard lock(mutex);
    return static_cast<float>(glowPercent) / 100.0f;
}

bool HitEffect::enabled() const {
    std::lock_guard lock(mutex);
    return active;
}

void HitEffect::reset(bool session) {
    std::lock_guard lock(mutex);
    if (session) active = false;
    error.clear();
    clearLocked();
}

void HitEffect::observe(uint64_t world, std::array<double, 3> next, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!active) return;
    strikes[nextSlot % strikes.size()] = {world, now, next};
    nextSlot = (nextSlot + 1) % strikes.size();
}

void HitEffect::append(uint64_t world, std::array<float, 3> eyePos, Clock::time_point now,
                       std::vector<render::Primitive>& output) const {
    std::lock_guard lock(mutex);
    if (!active) return;
    const Vec3 eye{eyePos[0], eyePos[1], eyePos[2]};
    const double widthScale = std::clamp(static_cast<double>(lineWidthValue) / 3.0, 0.35, 3.0);
    const double glowScale = static_cast<double>(glowPercent) / 100.0;
    const bool defaultWhite = (rgb & 0x00ffffffU) == 0x00ffffffU;
    const double userR = static_cast<double>((rgb >> 16U) & 0xffU) / 255.0;
    const double userG = static_cast<double>((rgb >> 8U) & 0xffU) / 255.0;
    const double userB = static_cast<double>(rgb & 0xffU) / 255.0;
    const std::array<double, 3> coreRgb = defaultWhite
        ? std::array<double, 3>{0.96, 0.99, 1.0}
        : std::array<double, 3>{0.65 + 0.35 * userR, 0.65 + 0.35 * userG, 0.65 + 0.35 * userB};
    const std::array<double, 3> haloRgb = defaultWhite
        ? std::array<double, 3>{0.57, 0.61, 1.0}
        : std::array<double, 3>{userR, userG, userB};

    for (const Strike& strike : strikes) {
        if (strike.world != world) continue;
        const Clock::duration age = now - strike.born;
        if (age < Clock::duration::zero() || age >= lifetime) continue;
        const double progress = std::chrono::duration<double>(age).count() /
            std::chrono::duration<double>(lifetime).count();
        const double flicker = 0.69 + 0.31 * std::fabs(std::sin(51.0 * progress));
        const double fade = std::min(1.0, (1.0 - progress) * 2.4);
        const double opacity = std::min(0.98, strikeStrength * flicker * fade);
        const uint32_t coreColor = packArgb(coreRgb[0], coreRgb[1], coreRgb[2], opacity);
        const uint32_t haloColor = packArgb(haloRgb[0], haloRgb[1], haloRgb[2], opacity * 0.24 * glowScale);
        const uint32_t branchColor1 = packArgb(haloRgb[0], haloRgb[1], haloRgb[2], opacity * 0.55 * glowScale);
        const uint32_t branchColor2 = packArgb(haloRgb[0], haloRgb[1], haloRgb[2], opacity * 0.35 * glowScale);

        std::array<Vec3, 6> bolt{};
        for (int step = 0; step < 6; ++step) {
            const double bend = (step == 0 || step == 5) ? 0.0 : ((step & 1) ? 0.18 : -0.17);
            const double zCurve = ((step % 3 == 1) ? -0.15 : 0.11) * std::sin(std::numbers::pi * step / 5.0);
            bolt[step] = add3(strike.point, {
                bend + 0.035 * std::sin(38.0 * progress + step),
                boltHeight * (1.0 - static_cast<double>(step) / 5.0),
                zCurve
            });
        }
        for (int step = 0; step < 5; ++step) {
            if (glowScale > 0.01) {
                appendCameraRibbon(bolt[step], bolt[step + 1], eye,
                    (0.22 - 0.018 * step) * widthScale, haloColor, output);
            }
            appendCameraRibbon(bolt[step], bolt[step + 1], eye,
                (0.105 - 0.006 * step) * widthScale, coreColor, output);
        }
        for (int branch = 0; branch < 3; ++branch) {
            const Vec3 source = bolt[branch + 1];
            const double sign = (branch & 1) ? -1.0 : 1.0;
            const Vec3 elbow = add3(source, {sign * 1.8 * (0.30 + 0.08 * branch), -0.65, sign * 0.11});
            const Vec3 tip = add3(elbow, {sign * 0.25, -0.38, -sign * 0.07});
            appendCameraRibbon(source, elbow, eye, 0.029 * widthScale, branchColor1, output);
            appendCameraRibbon(elbow, tip, eye, 0.021 * widthScale, branchColor2, output);
        }
        if (progress < 0.55) {
            const double groundAlpha = opacity * (1.0 - progress / 0.55);
            const uint32_t groundColor = packArgb(coreRgb[0], coreRgb[1], coreRgb[2], groundAlpha * 0.72);
            const double tipRadius = 0.33 + 0.73 * progress;
            for (int ray = 0; ray < 8; ++ray) {
                const double angle = twoPi * ray / 8.0;
                const Vec3 b0 = add3(strike.point, {0.08 * std::cos(angle - 0.16), 0.03, 0.08 * std::sin(angle - 0.16)});
                const Vec3 b1 = add3(strike.point, {0.08 * std::cos(angle + 0.16), 0.03, 0.08 * std::sin(angle + 0.16)});
                const Vec3 tip = add3(strike.point, {tipRadius * std::cos(angle), 0.03, tipRadius * std::sin(angle)});
                appendTri(b0, tip, b1, groundColor, output);
            }
        }
    }
}

void HitEffect::failed(const Error& failure) {
    std::lock_guard lock(mutex);
    active = false;
    error = failure.what();
    clearLocked();
}

void HitEffect::clearLocked() {
    strikes = {};
    nextSlot = 0;
}

Feature HitEffect::descriptor() {
    Feature feature{"hitEffect", "攻击闪电", "视觉",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.hitEffect.status(call.game.playerActionPort.observationReady());
        }}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.hitEffect.toggle(call.game.playerActionPort.observationReady());
        }}, {"setEnabled", ControlAccess::Authorized, [](const FeatureCall& call) {
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
            return call.game.hitEffect.setEnabled(
                call.game.playerActionPort.observationReady(), cJSON_IsTrue(value));
        }}, {"configure", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.hitEffect.configure(call.game.playerActionPort.observationReady(), *call.args);
        }}}};
    feature.settings = schema;
    feature.scriptToggle = "toggleHitEffect";
    feature.renders = [](const Startup& game) { return game.hitEffect.enabled(); };
    feature.render = [](Startup& game, const FeatureRender& frame) {
        game.geometry.clear();
        game.hitEffect.append(frame.world, frame.view.eye, HitEffect::Clock::now(), game.geometry);
        if (game.geometry.empty()) return;
        try {
            game.worldBatch.drawGeometry(frame.view, game.geometry, frame.viewport, true, true);
        } catch (const Error& error) {
            game.hitEffect.failed(error);
        }
    };
    feature.reset = [](Startup& game, FeatureReset reason) {
        game.hitEffect.reset(reason == FeatureReset::Session);
    };
    return feature;
}

}
