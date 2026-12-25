#include "WorldBatch.h"
#include "Pass.h"
#include "ShaderProgram.h"
#include "game/WeatherEnhancement.h"
#include <GLES3/gl3.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace infinite::render {
namespace {

constexpr size_t kMaxRainRibbons = 1600;
constexpr size_t kMaxSnowParticles = 140;
constexpr size_t kMaxImpacts = 64;
constexpr size_t kSplashDroplets = 3;
constexpr float kSurfaceRadius = 22.0f;
constexpr float kSnowRadius = 18.0f;
constexpr float kPuddleBodyOpacity = 0.48f;
constexpr float kPuddleFresnelOpacity = 0.32f;
constexpr float kPuddleBodyReflection = 0.46f;
constexpr float kPuddleFresnelReflection = 0.54f;
constexpr float kWetFilmOpacity = 0.12f;
constexpr float kRippleThickness = 0.042f;
constexpr float kRippleAgeThickness = 0.018f;
constexpr float kRippleBodyOpacity = 0.64f;
constexpr float kRippleGrazingOpacity = 0.18f;
constexpr float kRippleAgeFalloff = 1.05f;
constexpr size_t kMaxWeatherVertices = 32768;

struct WVertex {
    float x, y, z;
    float r, g, b, a;
    float u, v;
    float material, detail;
    float localX, localZ, neighbours, wetness;
};

constexpr const char* weatherVertexShader = R"(#version 300 es
precision highp float;
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec4 aColor;
layout(location = 2) in vec2 aUv;
layout(location = 3) in vec2 aMaterial;
layout(location = 4) in vec4 aSurface;
uniform mat4 uMvp;
out vec4 vColor;
out vec2 vUv;
out vec3 vPosition;
flat out vec2 vMaterial;
out vec2 vSurfaceLocal;
flat out vec2 vSurfaceFlags;
void main() {
    gl_Position = uMvp * vec4(aPosition, 1.0);
    vColor = aColor;
    vUv = aUv;
    vPosition = aPosition;
    vMaterial = aMaterial;
    vSurfaceLocal = aSurface.xy;
    vSurfaceFlags = aSurface.zw;
}
)";

constexpr const char* weatherFragmentShader = R"(#version 300 es
precision highp float;
precision highp int;
in vec4 vColor;
in vec2 vUv;
in vec3 vPosition;
flat in vec2 vMaterial;
in vec2 vSurfaceLocal;
flat in vec2 vSurfaceFlags;
uniform float uTime;
uniform vec2 uPatternOrigin;
uniform vec4 uPuddleStrength;
uniform float uWetFilmOpacity;
uniform vec2 uSurfaceRange;
uniform vec4 uRippleStrength;
uniform float uRippleFalloff;
out vec4 fragColor;
uint mixBits(uint n) {
    n ^= n >> 16u; n *= 0x7feb352du;
    n ^= n >> 15u; n *= 0x846ca68bu;
    return n ^ (n >> 16u);
}
float lattice(ivec2 cell, int period) {
    ivec2 wrapped = ((cell % period) + period) % period;
    uint seed = uint(wrapped.x) * 0x9e3779b9u ^ uint(wrapped.y) * 0x85ebca6bu ^ 0x68bc21ebu;
    return float(mixBits(seed) & 0x00ffffffu) / 16777216.0;
}
vec3 noiseGradient(vec2 p, int period) {
    ivec2 cell = ivec2(floor(p));
    vec2 raw = fract(p);
    vec2 f = raw * raw * (3.0 - 2.0 * raw);
    vec2 df = 6.0 * raw * (1.0 - raw);
    float a = lattice(cell, period);
    float b = lattice(cell + ivec2(1, 0), period);
    float c = lattice(cell + ivec2(0, 1), period);
    float d = lattice(cell + ivec2(1, 1), period);
    return vec3(mix(mix(a, b, f.x), mix(c, d, f.x), f.y),
                mix(b - a, d - c, f.y) * df.x, mix(c - a, d - b, f.x) * df.y);
}
float valueNoise(vec2 p, int period) { return noiseGradient(p, period).x; }
float puddleMask(vec2 world, float wetness) {
    float n = valueNoise(world * 0.125, 8) * 0.78 + valueNoise(world * 0.25 + vec2(5.37, -2.11), 16) * 0.22;
    float threshold = 0.71 - wetness * 0.38;
    return smoothstep(threshold - 0.06, threshold + 0.09, n);
}
float shoreMask() {
    uint edges = uint(vSurfaceFlags.x + 0.5);
    vec2 p = clamp(vSurfaceLocal, 0.0, 1.0);
    float mask = 1.0;
    if ((edges & 1u) == 0u) mask *= smoothstep(0.0, 0.13, p.x);
    if ((edges & 2u) == 0u) mask *= smoothstep(0.0, 0.13, 1.0 - p.x);
    if ((edges & 4u) == 0u) mask *= smoothstep(0.0, 0.13, p.y);
    if ((edges & 8u) == 0u) mask *= smoothstep(0.0, 0.13, 1.0 - p.y);
    if ((edges & 16u) == 0u) mask *= smoothstep(0.0, 0.13, length(p));
    if ((edges & 32u) == 0u) mask *= smoothstep(0.0, 0.13, length(vec2(1.0 - p.x, p.y)));
    if ((edges & 64u) == 0u) mask *= smoothstep(0.0, 0.13, length(vec2(p.x, 1.0 - p.y)));
    if ((edges & 128u) == 0u) mask *= smoothstep(0.0, 0.13, length(1.0 - p));
    return mask;
}
void main() {
    vec3 color = vColor.rgb;
    float alpha = vColor.a;
    if (vMaterial.x < 0.5) {
        alpha *= (1.0 - smoothstep(0.22, 1.0, abs(vUv.x))) * (1.0 - smoothstep(0.65, 1.0, abs(vUv.y)));
    } else if (vMaterial.x < 1.5) {
        vec2 world = vPosition.xz + uPatternOrigin;
        float mask = puddleMask(world, vSurfaceFlags.y);
        vec2 drift = vec2(uTime * 0.032, -uTime * 0.024);
        vec2 slope = noiseGradient(world * 0.5 + drift, 32).yz * 0.035;
        vec3 normal = normalize(vec3(-slope.x, 1.0, -slope.y));
        vec3 view = normalize(-vPosition + vec3(0.0, 0.00001, 0.0));
        float fresnel = 0.04 + 0.96 * pow(1.0 - clamp(dot(normal, view), 0.0, 1.0), 5.0);
        vec3 reflected = reflect(-view, normal);
        vec3 sky = mix(vec3(0.56, 0.60, 0.62), vec3(0.25, 0.31, 0.35), smoothstep(0.0, 0.80, reflected.y));
        vec2 cloudDir = reflected.xz / max(0.30, abs(reflected.y));
        float cloud = smoothstep(0.28, 0.74, valueNoise(cloudDir * 1.3 + world * 0.03125 + drift * 0.4, 2));
        sky = mix(sky * 0.84, sky + vec3(0.08, 0.08, 0.07), cloud);
        float reflection = uPuddleStrength.z + fresnel * uPuddleStrength.w;
        vec3 waterColor = mix(vec3(0.055, 0.075, 0.083), sky, reflection);
        float filmAlpha = vSurfaceFlags.y * uWetFilmOpacity;
        float poolAlpha = vSurfaceFlags.y * mask * (uPuddleStrength.x + fresnel * uPuddleStrength.y);
        float combined = filmAlpha + (1.0 - filmAlpha) * poolAlpha;
        color = (vec3(0.025, 0.035, 0.038) * filmAlpha * (1.0 - poolAlpha) + waterColor * poolAlpha) / max(0.00001, combined);
        float rangeFade = 1.0 - smoothstep(uSurfaceRange.x, uSurfaceRange.y, length(vPosition.xz));
        alpha *= combined * shoreMask() * rangeFade;
    } else if (vMaterial.x < 2.5) {
        float age = vMaterial.y;
        float radius = length(vUv);
        float front = 0.10 + age * 0.88;
        float thickness = uRippleStrength.x + age * uRippleStrength.y;
        float aa = min(0.035, fwidth(radius) * 0.75);
        float ring = 1.0 - smoothstep(thickness * 0.32, thickness, max(0.0, abs(radius - front) - aa));
        float trough = 1.0 - smoothstep(thickness * 0.25, thickness * 0.95,
                                        max(0.0, abs(radius - max(0.01, front - thickness * 1.85)) - aa));
        float second = (1.0 - smoothstep(thickness * 0.25, thickness * 0.8,
                                         abs(radius - max(0.035, front - 0.24)))) * smoothstep(0.16, 0.36, age) * 0.22;
        vec2 world = vPosition.xz + uPatternOrigin;
        float water = vSurfaceFlags.y > 1.5 ? 1.0 : puddleMask(world, vSurfaceFlags.y);
        float viewY = abs(vPosition.y) * inversesqrt(max(dot(vPosition, vPosition), 0.00000001));
        float grazing = (1.0 - clamp(viewY, 0.0, 1.0));
        grazing *= grazing;
        vec2 radial = vUv * inversesqrt(max(dot(vUv, vUv), 0.00000001));
        vec2 eye = -vPosition.xz * inversesqrt(max(dot(vPosition.xz, vPosition.xz), 0.00000001));
        float crest = max(ring * (0.76 + 0.24 * abs(dot(radial, eye))), second);
        float dark = trough * 0.52;
        vec3 highlight = mix(vec3(0.58, 0.69, 0.73), vec3(0.78, 0.85, 0.87), grazing);
        color = mix(vec3(0.035, 0.062, 0.073), highlight, crest / max(0.00001, crest + dark));
        alpha *= max(crest, dark) * pow(1.0 - age, uRippleFalloff) * water * shoreMask() *
                 (uRippleStrength.z + grazing * uRippleStrength.w);
    } else if (vMaterial.x < 3.5) {
        alpha *= 1.0 - smoothstep(0.20, 1.0, dot(vUv, vUv));
        color = mix(color, vec3(0.94, 0.98, 1.0), (1.0 - abs(vUv.x)) * 0.22);
    }
    if (alpha < 0.004) discard;
    fragColor = vec4(color, alpha);
}
)";

uint32_t mixHash(uint32_t v) {
    v ^= v >> 16U; v *= 0x7feb352dU;
    v ^= v >> 15U; v *= 0x846ca68bU;
    return v ^ (v >> 16U);
}
float unitHash(uint32_t v) { return static_cast<float>(mixHash(v) & 0x00ffffffU) / 16777216.0f; }
float fractF(float v) { return v - std::floor(v); }
float relCoord(int32_t coord, float cam) { return static_cast<float>(static_cast<double>(coord) - cam); }
float wrapPattern(float coord) {
    const float m = std::fmod(coord, 64.0f);
    return m < 0.0f ? m + 64.0f : m;
}
std::pair<float, float> billboardRight(float rx, float rz) {
    const float sq = rx * rx + rz * rz;
    if (!std::isfinite(sq) || sq < 0.0001f) return {1.0f, 0.0f};
    const float inv = 1.0f / std::sqrt(sq);
    return {rz * inv, -rx * inv};
}

void pushQuad(std::vector<WVertex>& out, const std::array<float, 3>& a, const std::array<float, 3>& b,
              const std::array<float, 3>& c, const std::array<float, 3>& d,
              const std::array<float, 4>& col, float mat, float det = 0.0f) {
    if (out.size() + 6 > kMaxWeatherVertices) return;
    const auto v = [&](const std::array<float, 3>& p, float u, float vv) {
        out.push_back({p[0], p[1], p[2], col[0], col[1], col[2], col[3], u, vv, mat, det, 0, 0, 0, 0});
    };
    v(a, -1, 1); v(b, 1, 1); v(c, -1, -1);
    v(c, -1, -1); v(b, 1, 1); v(d, 1, -1);
}

void appendPuddles(std::vector<WVertex>& out, const game::WeatherEnhancement::Scene& scene,
                   const std::array<float, 3>& eye) {
    if (scene.wetness <= 0.01f) return;
    for (const auto& cell : scene.surfaces) {
        if (cell.water || out.size() + 6 > kMaxWeatherVertices) continue;
        const float x = relCoord(cell.x, eye[0]);
        const float z = relCoord(cell.z, eye[2]);
        const float y = cell.topY - eye[1] + 0.016f;
        if (std::fabs(x) > kSurfaceRadius + 2.0f || std::fabs(z) > kSurfaceRadius + 2.0f || std::fabs(y) > 64.0f)
            continue;
        const auto corner = [&](float lx, float lz) {
            out.push_back({x + lx, y, z + lz, 0, 0, 0, 1, (lx - 0.5f) * 2.0f, (lz - 0.5f) * 2.0f,
                           1.0f, 0.0f, lx, lz, static_cast<float>(cell.neighbours), scene.wetness});
        };
        corner(0, 0); corner(1, 0); corner(0, 1);
        corner(0, 1); corner(1, 0); corner(1, 1);
    }
}

void appendRainAndImpacts(std::vector<WVertex>& out, const game::WeatherEnhancement::Scene& scene,
                          const std::array<float, 3>& eye, float seconds) {
    const size_t rainBudget = static_cast<size_t>(std::clamp(scene.intensity, 0.0f, 1.0f) * kMaxRainRibbons);
    if (rainBudget == 0 || scene.surfaces.empty()) return;
    struct Ranked { size_t index; float distSq; };
    std::vector<Ranked> ranked;
    ranked.reserve(scene.surfaces.size());
    for (size_t i = 0; i < scene.surfaces.size(); ++i) {
        const auto& c = scene.surfaces[i];
        const float dx = relCoord(c.x, eye[0]) + 0.5f;
        const float dz = relCoord(c.z, eye[2]) + 0.5f;
        if (std::fabs(dx) > kSurfaceRadius + 1.5f || std::fabs(dz) > kSurfaceRadius + 1.5f ||
            std::fabs(c.topY - eye[1]) >= 64.0f) continue;
        ranked.push_back({i, dx * dx + dz * dz});
    }
    std::sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) { return a.distSq < b.distSq; });

    size_t impacts = 0;
    for (const Ranked& entry : ranked) {
        if (impacts >= kMaxImpacts) break;
        const auto& cell = scene.surfaces[entry.index];
        if (eye[1] <= cell.topY + 0.03f) continue;
        const uint32_t seedBase = mixHash(static_cast<uint32_t>(cell.x) * 0x9e3779b9U ^
                                          static_cast<uint32_t>(cell.z) * 0x85ebca6bU ^ 0x68bc21ebU);
        const float period = (1.65f + unitHash(seedBase + 3U) * 2.15f) / (0.55f + scene.intensity * 0.45f);
        const float cycle = seconds / period + unitHash(seedBase + 7U);
        const uint32_t seed = seedBase + static_cast<uint32_t>(cycle) * 0x27d4eb2dU;
        const float phase = 0.10f + unitHash(seed + 11U) * 0.18f;
        const float age = (cycle - std::floor(cycle) - phase) * period;
        const float life = 0.82f + unitHash(seed + 13U) * 0.22f;
        if (age < -0.14f || age >= life) continue;
        ++impacts;
        const float lx = 0.08f + unitHash(seed + 19U) * 0.84f;
        const float lz = 0.08f + unitHash(seed + 23U) * 0.84f;
        const float radius = 0.34f + unitHash(seed + 29U) * 0.22f;
        const float fade = std::max(0.25f, 1.0f - entry.distSq / (2.65f * kSurfaceRadius * kSurfaceRadius));
        const float alpha = scene.intensity * fade * (cell.water ? 0.65f : 0.60f);
        const float rx = relCoord(cell.x, eye[0]);
        const float rz = relCoord(cell.z, eye[2]);
        if (age < 0.0f) {
            const float y = cell.topY - eye[1] + 0.042f + (-age) * 9.0f;
            const auto [rgtX, rgtZ] = billboardRight(rx + lx, rz + lz);
            const float dx = rgtX * 0.011f, dz = rgtZ * 0.011f;
            pushQuad(out, {rx + lx - dx, y + 0.16f, rz + lz - dz}, {rx + lx + dx, y + 0.16f, rz + lz + dz},
                     {rx + lx - dx, y, rz + lz - dz}, {rx + lx + dx, y, rz + lz + dz},
                     {0.70f, 0.80f, 0.86f, alpha * 0.55f}, 0.0f);
            continue;
        }
        if (out.size() + 6 <= kMaxWeatherVertices) {
            const float left = std::max(0.0f, lx - radius), right = std::min(1.0f, lx + radius);
            const float north = std::max(0.0f, lz - radius), south = std::min(1.0f, lz + radius);
            const float ry = cell.topY - eye[1] + 0.027f;
            const float wetFlag = cell.water ? 2.0f : scene.wetness;
            const auto corner = [&](float cx, float cz) {
                out.push_back({rx + cx, ry, rz + cz, 0, 0, 0, alpha, (cx - lx) / radius, (cz - lz) / radius,
                               2.0f, age / life, cx, cz, static_cast<float>(cell.neighbours), wetFlag});
            };
            corner(left, north); corner(right, north); corner(left, south);
            corner(left, south); corner(right, north); corner(right, south);
        }
        if (age < 0.30f) {
            for (size_t d = 0; d < kSplashDroplets; ++d) {
                const uint32_t ds = seed + static_cast<uint32_t>(d) * 0x9e3779b9U;
                const float ang = unitHash(ds + 11U) * 6.2831853f;
                const float hSpd = 0.26f + unitHash(ds + 13U) * 0.44f;
                const float sx = std::clamp(lx + std::cos(ang) * hSpd * age, 0.02f, 0.98f);
                const float sz = std::clamp(lz + std::sin(ang) * hSpd * age, 0.02f, 0.98f);
                const float h = std::max(0.018f, (1.6f + unitHash(ds + 17U) * 1.1f) * age - 5.8f * age * age);
                const float sy = cell.topY - eye[1] + 0.030f + h;
                const auto [rgtX, rgtZ] = billboardRight(rx + sx, rz + sz);
                const float hw = 0.013f + unitHash(ds + 23U) * 0.008f;
                const float hh = 0.021f + unitHash(ds + 29U) * 0.014f;
                pushQuad(out, {rx + sx - rgtX * hw, sy + hh, rz + sz - rgtZ * hw},
                         {rx + sx + rgtX * hw, sy + hh, rz + sz + rgtZ * hw},
                         {rx + sx - rgtX * hw, sy - hh, rz + sz - rgtZ * hw},
                         {rx + sx + rgtX * hw, sy - hh, rz + sz + rgtZ * hw},
                         {0.76f, 0.91f, 1.0f, alpha * 0.74f * (1.0f - age / 0.30f)}, 3.0f);
            }
        }
    }

    size_t ribbons = 0;
    const float bandTop = std::floor(eye[1] / 16.0f) * 16.0f + 30.0f;
    for (uint32_t layer = 0; layer < 8U && ribbons < rainBudget; ++layer) {
        for (const Ranked& entry : ranked) {
            if (ribbons >= rainBudget) break;
            const auto& cell = scene.surfaces[entry.index];
            if (cell.topY >= eye[1] + 14.0f) continue;
            const uint32_t seed = mixHash(static_cast<uint32_t>(cell.x) * 0x9e3779b9U ^
                                          static_cast<uint32_t>(cell.z) * 0x85ebca6bU ^ 0x68bc21ebU) +
                                  layer * 0xc2b2ae35U;
            const float speed = 11.0f + unitHash(seed + 29U) * 5.0f;
            const float cycle = seconds * speed / 32.0f + unitHash(seed + 17U);
            const uint32_t cSeed = seed + static_cast<uint32_t>(cycle) * 0x27d4eb2dU;
            const float y = bandTop - fractF(cycle) * 32.0f;
            const float len = 0.82f + unitHash(seed + 31U) * 0.72f;
            const float bottom = std::max(y, std::max(cell.topY + 0.018f, eye[1] - 18.0f));
            const float top = std::min(y + len, eye[1] + 14.0f);
            if (top <= bottom + 0.012f) continue;
            const float lx = 0.12f + unitHash(cSeed + 41U) * 0.76f;
            const float lz = 0.12f + unitHash(cSeed + 47U) * 0.76f;
            const float rx = relCoord(cell.x, eye[0]) + lx;
            const float rz = relCoord(cell.z, eye[2]) + lz;
            const auto [rgtX, rgtZ] = billboardRight(rx, rz);
            const float hw = 0.014f + unitHash(seed + 59U) * 0.011f;
            const float wx = -0.045f - unitHash(seed + 67U) * 0.040f;
            const float wz = (unitHash(seed + 71U) - 0.5f) * 0.065f;
            const float tOff = top - y, bOff = bottom - y;
            const float dx = rgtX * hw, dz = rgtZ * hw;
            const float fade = std::max(0.25f, 1.0f - entry.distSq / (2.65f * kSurfaceRadius * kSurfaceRadius));
            pushQuad(out, {rx + wx * tOff - dx, top - eye[1], rz + wz * tOff - dz},
                     {rx + wx * tOff + dx, top - eye[1], rz + wz * tOff + dz},
                     {rx + wx * bOff - dx, bottom - eye[1], rz + wz * bOff - dz},
                     {rx + wx * bOff + dx, bottom - eye[1], rz + wz * bOff + dz},
                     {0.71f, 0.86f, 0.98f, scene.intensity * (0.22f + unitHash(seed + 101U) * 0.15f) * fade}, 0.0f);
            ++ribbons;
        }
    }
}

void appendSnow(std::vector<WVertex>& out, float intensity, float seconds) {
    const size_t count = static_cast<size_t>(std::clamp(intensity, 0.0f, 1.0f) * kMaxSnowParticles);
    for (size_t i = 0; i < count; ++i) {
        const uint32_t seed = static_cast<uint32_t>(i) * 0x85ebca6bU + 0x02e5be93U;
        const float phase = unitHash(seed + 3U);
        const float drift = seconds * (0.7f + unitHash(seed + 5U) * 0.45f) + phase * 6.2831853f;
        const float fall = fractF(seconds * (0.18f + unitHash(seed + 7U) * 0.14f) + phase);
        const float cx = (unitHash(seed + 11U) * 2.0f - 1.0f) * kSnowRadius + std::sin(drift) * 1.5f;
        const float cz = (unitHash(seed + 13U) * 2.0f - 1.0f) * kSnowRadius + std::cos(drift * 0.83f) * 1.3f;
        const float cy = 10.0f - fall * 23.0f + std::sin(drift * 1.4f) * 0.32f;
        const float s = 0.018f + unitHash(seed + 19U) * 0.026f;
        const std::array<float, 4> col{0.84f, 0.94f, 1.0f, intensity * (0.52f + unitHash(seed + 23U) * 0.38f)};
        pushQuad(out, {cx - s, cy - s, cz}, {cx + s, cy + s, cz}, {cx, cy - s, cz}, {cx, cy + s, cz}, col, 4.0f);
        pushQuad(out, {cx, cy - s, cz - s}, {cx, cy + s, cz + s}, {cx, cy - s, cz}, {cx, cy + s, cz}, col, 4.0f);
        pushQuad(out, {cx - s, cy, cz - s}, {cx + s, cy, cz + s}, {cx, cy, cz - s}, {cx, cy, cz + s}, col, 4.0f);
    }
}

thread_local std::vector<WVertex> weatherVertices;

} // namespace

void WorldBatch::drawWeatherScene(const game::CameraSnapshot::View& camera,
                                  const game::WeatherEnhancement::Scene& scene,
                                  int64_t nowMs, float puddleScale, float rippleScale) {
    if (scene.underwater) return;
    selectContext();
    weatherVertices.clear();
    if (weatherVertices.capacity() < 8192) weatherVertices.reserve(8192);
    const float seconds = static_cast<float>((nowMs % 3600000LL) * 0.001);
    if (scene.kind == game::WeatherEnhancement::Kind::Snow) {
        appendSnow(weatherVertices, scene.intensity, seconds);
    } else {
        appendPuddles(weatherVertices, scene, camera.eye);
        if (scene.kind == game::WeatherEnhancement::Kind::Rain)
            appendRainAndImpacts(weatherVertices, scene, camera.eye, seconds);
    }
    if (weatherVertices.empty()) return;

    const Pass pass;
    if (!weatherProgram) weatherProgram = linkProgram(weatherVertexShader, weatherFragmentShader);
    if (!weatherArray) {
        glGenVertexArrays(1, &weatherArray);
        glGenBuffers(1, &weatherBuffer);
        glBindVertexArray(weatherArray);
        glBindBuffer(GL_ARRAY_BUFFER, weatherBuffer);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(WVertex),
            reinterpret_cast<const void*>(offsetof(WVertex, x)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(WVertex),
            reinterpret_cast<const void*>(offsetof(WVertex, r)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(WVertex),
            reinterpret_cast<const void*>(offsetof(WVertex, u)));
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(WVertex),
            reinterpret_cast<const void*>(offsetof(WVertex, material)));
        glEnableVertexAttribArray(4);
        glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(WVertex),
            reinterpret_cast<const void*>(offsetof(WVertex, localX)));
    }
    glUseProgram(weatherProgram);
    glUniformMatrix4fv(glGetUniformLocation(weatherProgram, "uMvp"), 1, GL_FALSE, camera.matrix.data());
    glUniform1f(glGetUniformLocation(weatherProgram, "uTime"), seconds);
    glUniform2f(glGetUniformLocation(weatherProgram, "uPatternOrigin"),
                wrapPattern(camera.eye[0]), wrapPattern(camera.eye[2]));
    glUniform4f(glGetUniformLocation(weatherProgram, "uPuddleStrength"),
                kPuddleBodyOpacity * puddleScale, kPuddleFresnelOpacity * puddleScale,
                kPuddleBodyReflection, kPuddleFresnelReflection);
    glUniform1f(glGetUniformLocation(weatherProgram, "uWetFilmOpacity"), kWetFilmOpacity);
    glUniform2f(glGetUniformLocation(weatherProgram, "uSurfaceRange"), kSurfaceRadius, kSurfaceRadius * 1.4375f);
    glUniform4f(glGetUniformLocation(weatherProgram, "uRippleStrength"),
                kRippleThickness, kRippleAgeThickness,
                kRippleBodyOpacity * rippleScale, kRippleGrazingOpacity * rippleScale);
    glUniform1f(glGetUniformLocation(weatherProgram, "uRippleFalloff"), kRippleAgeFalloff);
    glBindVertexArray(weatherArray);
    glBindBuffer(GL_ARRAY_BUFFER, weatherBuffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(weatherVertices.size() * sizeof(WVertex)),
        weatherVertices.data(), GL_STREAM_DRAW);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(weatherVertices.size()));
}

}
