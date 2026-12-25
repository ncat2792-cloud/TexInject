#include "WorldBatch.h"
#include "Pass.h"
#include "ShaderProgram.h"
#include <GLES3/gl3.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace infinite::render {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTau = kPi * 2.0f;
constexpr float kSkyRadius = 96.0f;
constexpr size_t kCurtainCount = 3;
constexpr size_t kHorizontalSegments = 64;
constexpr size_t kVerticalSegments = 4;
constexpr int kMeteorSegments = 9;
constexpr int kStarCount = 160;
constexpr size_t kMaxSkyVertices = 8192;
constexpr float kAuroraPeriodSeconds = 480.0f;

struct Vec3 { float x, y, z; };
struct Rgb { float r, g, b; };
struct SkyVertex {
    float x, y, z;
    float r, g, b, a;
    float u, v, kind, seed;
};

struct CurtainColumn {
    float azimuth, leanWave, lowerEdge, height, elevationWave;
};

struct Meteor {
    int64_t spawnedMs = 0;
    int64_t durationMs = 0;
    float azimuth = 0.0f;
    float elevation = 0.0f;
    float travelAzimuth = 0.0f;
    float travelElevation = 0.0f;
    float brightness = 1.0f;
};

struct Star {
    std::array<Vec3, 4> corners;
    Rgb color;
    float phase;
    float rate;
};

struct MeteorState {
    uint64_t world = 0;
    int64_t lastRenderMs = 0;
    int64_t nextSpawnMs = 0;
    uint32_t rng = 0x315f7483U;
    std::array<Meteor, 6> slots{};
};

constexpr const char* skyVertexShader = R"(#version 300 es
precision highp float;
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec4 aColor;
layout(location = 2) in vec4 aCurtain;
uniform mat4 uMvp;
out vec4 vColor;
out vec2 vCurtainUv;
flat out vec2 vEffect;
void main() {
    vec4 clip = uMvp * vec4(aPosition, 1.0);
    gl_Position = vec4(clip.xy, clip.w * (1.0 - 1.0e-5), clip.w);
    vColor = aColor;
    vCurtainUv = aCurtain.xy;
    vEffect = aCurtain.zw;
}
)";

constexpr const char* skyFragmentShader = R"(#version 300 es
precision highp float;
precision highp int;
in vec4 vColor;
in vec2 vCurtainUv;
flat in vec2 vEffect;
uniform float uAuroraTime;
out vec4 fragColor;
const float TAU = 6.28318530718;
float hash(float p) {
    uint value = uint(int(p));
    value ^= value >> 16u;
    value *= 0x7feb352du;
    value ^= value >> 15u;
    value *= 0x846ca68bu;
    value ^= value >> 16u;
    return float(value & 0x00ffffffu) / 16777215.0;
}
float noise(float p) {
    float cell = floor(p);
    float f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(hash(cell), hash(cell + 1.0), f);
}
void main() {
    if (vEffect.x < 0.5) {
        fragColor = vec4(vColor.rgb * vColor.a, vColor.a);
        return;
    }
    float u = vCurtainUv.x;
    float v = vCurtainUv.y;
    float seed = vEffect.y;
    float phase = uAuroraTime * (TAU / 480.0);
    float drift = 0.12 * sin(phase * 3.0 + seed);
    float strand = u + drift + 0.012 * sin(u * 19.0 + phase * 5.0 + seed)
                   + v * 0.013 * sin(u * 11.0 - phase * 2.0 + seed);
    float envelope = 0.16 + 0.84 * noise(u * 6.0 + seed * 4.3 + 0.26 * sin(phase * 2.0 + seed));
    float bundles = noise(strand * 23.0 + seed * 13.1);
    float rayNoise = noise(strand * 137.0 + seed * 7.9);
    float rayPhase = strand * 154.0 + noise(strand * 71.0 + seed) * 1.2;
    float fineRay = pow(0.5 + 0.5 * sin(rayPhase * TAU), 6.0);
    fineRay = mix(fineRay, 0.226, smoothstep(0.18, 0.8, fwidth(rayPhase)));
    rayNoise = mix(rayNoise, 0.5, smoothstep(0.4, 1.6, fwidth(strand * 137.0)));
    float rays = 0.15 + 0.75 * bundles * bundles + 0.20 * rayNoise + 0.12 * fineRay;
    float rayHeight = 0.46 + 0.47 * noise(strand * 11.0 + seed * 9.7);
    float lowerFade = smoothstep(0.025, 0.14, v);
    float upperFade = 1.0 - smoothstep(0.30, rayHeight, v);
    float body = lowerFade * upperFade * exp2(-1.25 * max(v - 0.16, 0.0));
    float footWidth = 0.035 + 0.018 * bundles;
    float foot = exp2(-pow((v - 0.145) / footWidth, 2.0)) * lowerFade;
    float halo = exp2(-16.0 * pow(v - 0.23, 2.0)) * smoothstep(0.0, 0.12, v) * (1.0 - smoothstep(0.55, 1.0, v));
    float ends = smoothstep(0.0, 0.13, u) * smoothstep(0.0, 0.13, 1.0 - u);
    float breathing = 0.90 + 0.10 * sin(phase * 7.0 + u * 9.0 + seed);
    float strength = vColor.a * ends * envelope * breathing * 1.65;
    float bodyLight = body * rays * 0.45 + halo * 0.045;
    float cyanBand = smoothstep(0.10, 0.30, v) * (1.0 - smoothstep(0.48, 0.78, v));
    float redTop = smoothstep(0.43, 0.62, v) * (1.0 - smoothstep(0.62, 0.91, v));
    float violetLower = smoothstep(0.17, 0.31, v) * (1.0 - smoothstep(0.34, 0.54, v));
    float colourVariation = 0.70 + 0.30 * noise(u * 4.4 + seed * 5.7);
    vec3 light = vec3(0.10, 1.0, 0.34) * bodyLight;
    light += vec3(0.05, 0.62, 1.0) * (bodyLight * cyanBand * (0.28 + 0.25 * colourVariation));
    light += vec3(1.0, 0.15, 0.24) * (body * rays * redTop * (0.12 + 0.10 * colourVariation));
    light += vec3(0.70, 0.16, 0.92) * (body * rays * violetLower * (0.075 + 0.075 * colourVariation));
    light += vec3(0.42, 1.0, 0.64) * (foot * (0.12 + 0.065 * bundles));
    fragColor = vec4(light * strength, 0.0);
}
)";

Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 mul(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec3 norm(Vec3 a) {
    const float sq = a.x * a.x + a.y * a.y + a.z * a.z;
    if (sq < 1e-8f || !std::isfinite(sq)) return {0, 0, 0};
    return mul(a, 1.0f / std::sqrt(sq));
}
Vec3 skyDir(float azimuth, float elevation) {
    const float h = std::cos(elevation);
    return {h * std::sin(azimuth), std::sin(elevation), -h * std::cos(azimuth)};
}
float clipW(const Vec3& p, const float mvp[16]) {
    return mvp[3] * p.x + mvp[7] * p.y + mvp[11] * p.z + mvp[15];
}
float clipW(const SkyVertex& v, const float mvp[16]) { return clipW(Vec3{v.x, v.y, v.z}, mvp); }
bool pointInView(Vec3 p, const float mvp[16]) {
    const float w = clipW(p, mvp);
    if (!std::isfinite(w) || w <= 0.25f) return false;
    const float x = mvp[0] * p.x + mvp[4] * p.y + mvp[8] * p.z + mvp[12];
    const float y = mvp[1] * p.x + mvp[5] * p.y + mvp[9] * p.z + mvp[13];
    return std::isfinite(x) && std::isfinite(y) && std::fabs(x) < 0.92f * w && std::fabs(y) < 0.88f * w;
}
float smoothStep(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
SkyVertex plainVertex(Vec3 p, Rgb c, float a) { return {p.x, p.y, p.z, c.r, c.g, c.b, a, 0, 0, 0, 0}; }

void appendTri(std::vector<SkyVertex>& out, const SkyVertex& a, const SkyVertex& b, const SkyVertex& c,
               const float mvp[16]) {
    if (out.size() + 3 > kMaxSkyVertices) return;
    if (clipW(a, mvp) <= 0.25f || clipW(b, mvp) <= 0.25f || clipW(c, mvp) <= 0.25f) return;
    out.push_back(a); out.push_back(b); out.push_back(c);
}

void appendQuad(std::vector<SkyVertex>& out, const SkyVertex& ll, const SkyVertex& lr,
                const SkyVertex& ul, const SkyVertex& ur, const float mvp[16]) {
    appendTri(out, ll, lr, ul, mvp);
    appendTri(out, ul, lr, ur, mvp);
}

CurtainColumn prepareColumn(size_t curtain, float u, float seconds) {
    constexpr std::array<float, kCurtainCount> centers{{-1.95f, 0.30f, 2.50f}};
    constexpr std::array<float, kCurtainCount> widths{{2.25f, 2.05f, 1.85f}};
    constexpr std::array<float, kCurtainCount> lowerEdges{{0.30f, 0.48f, 0.33f}};
    constexpr std::array<float, kCurtainCount> heights{{0.54f, 0.47f, 0.60f}};
    const float time = kTau * (seconds / kAuroraPeriodSeconds);
    const float phase = static_cast<float>(curtain) * 1.83f;
    return {
        centers[curtain] + (u - 0.5f) * widths[curtain] + 0.035f * std::sin(time + phase) +
            0.084f * std::sin(u * 8.7f + time * 4.0f + phase) +
            0.026f * std::sin(u * 17.1f - time * 9.0f + phase * 0.7f),
        std::sin(u * 5.4f + time * 3.0f + phase),
        lowerEdges[curtain] + 0.095f * std::sin(u * 7.1f + time * 2.0f + phase) +
            0.038f * std::sin(u * 19.1f - time * 5.0f + phase * 0.8f),
        heights[curtain] + 0.065f * std::sin(u * 7.8f - time * 3.0f + phase) +
            0.040f * std::sin(u * 17.5f + time * 7.0f + phase * 0.6f),
        std::sin(u * 9.7f + time * 8.0f + phase)
    };
}

SkyVertex auroraVertex(size_t curtain, const CurtainColumn& col, float u, float v, float nightFactor) {
    constexpr std::array<float, kCurtainCount> strengths{{1.0f, 0.83f, 0.72f}};
    const float az = col.azimuth + v * 0.030f * col.leanWave;
    const float el = col.lowerEdge + v * col.height + 0.018f * std::sin(v * kPi) * col.elevationWave;
    const Vec3 pos = mul(skyDir(az, el), kSkyRadius);
    return {pos.x, pos.y, pos.z, 1.0f, 1.0f, 1.0f, nightFactor * strengths[curtain],
            u, v, 1.0f, 1.37f + static_cast<float>(curtain) * 2.19f};
}

void appendAurora(std::vector<SkyVertex>& out, float auroraSec, float nightFactor, const float mvp[16]) {
    for (size_t c = 0; c < kCurtainCount; ++c) {
        std::array<SkyVertex, kVerticalSegments + 1> prev{};
        for (size_t h = 0; h <= kHorizontalSegments; ++h) {
            const float u = static_cast<float>(h) / static_cast<float>(kHorizontalSegments);
            const CurtainColumn col = prepareColumn(c, u, auroraSec);
            std::array<SkyVertex, kVerticalSegments + 1> cur{};
            for (size_t vIdx = 0; vIdx <= kVerticalSegments; ++vIdx) {
                cur[vIdx] = auroraVertex(c, col, u, static_cast<float>(vIdx) / kVerticalSegments, nightFactor);
            }
            if (h > 0) {
                for (size_t vIdx = 0; vIdx < kVerticalSegments; ++vIdx)
                    appendQuad(out, prev[vIdx], cur[vIdx], prev[vIdx + 1], cur[vIdx + 1], mvp);
            }
            prev = cur;
        }
    }
}

uint32_t starHash(uint32_t v) {
    v ^= v >> 16U; v *= 0x7feb352dU;
    v ^= v >> 15U; v *= 0x846ca68bU;
    return v ^ (v >> 16U);
}
float starUnit(uint32_t seed) { return static_cast<float>(starHash(seed) & 0xffffU) / 65535.0f; }

const std::array<Star, kStarCount>& starField() {
    static const std::array<Star, kStarCount> stars = [] {
        std::array<Star, kStarCount> res{};
        for (int i = 0; i < kStarCount; ++i) {
            const uint32_t seed = static_cast<uint32_t>(i) + 1U;
            const float az = -kPi + kTau * starUnit(seed * 0x9e3779b9U);
            const float el = std::asin(0.16f + 0.80f * starUnit(seed * 0x85ebca6bU));
            const Vec3 dir = skyDir(az, el);
            const Vec3 center = mul(dir, kSkyRadius);
            Vec3 side = norm(cross(dir, {0.0f, 1.0f, 0.0f}));
            if (side.x == 0 && side.y == 0 && side.z == 0) side = norm(cross(dir, {1.0f, 0.0f, 0.0f}));
            const Vec3 up = norm(cross(side, dir));
            const float phase = kTau * starUnit(seed * 0xc2b2ae35U);
            const float rate = 1.2f + 2.0f * starUnit(seed * 0x27d4eb2dU);
            const float jitter = starUnit(seed * 0x165667b1U);
            const float radius = jitter > 0.94f ? 0.145f : 0.070f + 0.034f * jitter;
            const float tint = starUnit(seed * 0xd3a2646cU);
            const Vec3 h = mul(side, radius), v = mul(up, radius);
            res[i] = {{{sub(sub(center, h), v), add(sub(center, v), h),
                        add(sub(center, h), v), add(add(center, h), v)}},
                      {0.83f + 0.17f * tint, 0.90f + 0.10f * tint, 1.0f}, phase, rate};
        }
        return res;
    }();
    return stars;
}

void appendStars(std::vector<SkyVertex>& out, float seconds, float nightFactor, const float mvp[16]) {
    for (const Star& star : starField()) {
        if (out.size() + 6 > kMaxSkyVertices) break;
        const auto& c = star.corners;
        if (clipW(c[1], mvp) <= 0.25f || clipW(c[2], mvp) <= 0.25f) continue;
        const bool first = clipW(c[0], mvp) > 0.25f;
        const bool second = clipW(c[3], mvp) > 0.25f;
        if (!first && !second) continue;
        const float wave = 0.5f + 0.5f * std::sin(seconds * star.rate + star.phase);
        const float flash = wave * wave * wave * wave;
        const float alpha = nightFactor * (0.25f + 0.25f * wave + 0.27f * flash);
        const SkyVertex lr = plainVertex(c[1], star.color, alpha);
        const SkyVertex ul = plainVertex(c[2], star.color, alpha);
        if (first) { out.push_back(plainVertex(c[0], star.color, alpha)); out.push_back(lr); out.push_back(ul); }
        if (second) { out.push_back(ul); out.push_back(lr); out.push_back(plainVertex(c[3], star.color, alpha)); }
    }
}

uint32_t nextRng(uint32_t& state) {
    state ^= state << 13U; state ^= state >> 17U; state ^= state << 5U;
    return state;
}
float rngUnit(uint32_t& state) { return static_cast<float>(nextRng(state) & 0xffffU) / 65535.0f; }

Vec3 meteorPos(const Meteor& m, float t) {
    return mul(skyDir(m.azimuth + m.travelAzimuth * t, m.elevation + m.travelElevation * t), kSkyRadius);
}

void updateAndAppendMeteors(MeteorState& state, uint64_t world, int64_t nowMs, float nightFactor,
                            const float mvp[16], std::vector<SkyVertex>& out) {
    if (state.world != world || state.lastRenderMs == 0 || nowMs - state.lastRenderMs > 2000) {
        state.world = world;
        state.rng ^= static_cast<uint32_t>(nowMs);
        if (state.rng == 0) state.rng = 0x315f7483U;
        state.slots.fill({});
        state.nextSpawnMs = nowMs + 300 + static_cast<int64_t>(rngUnit(state.rng) * 550.0f);
    }
    state.lastRenderMs = nowMs;
    if (nightFactor >= 0.22f && nowMs >= state.nextSpawnMs) {
        const int count = (nextRng(state.rng) & 3U) == 0U ? 2 : 1;
        for (int s = 0; s < count; ++s) {
            for (Meteor& slot : state.slots) {
                if (slot.spawnedMs && nowMs - slot.spawnedMs < slot.durationMs) continue;
                for (int attempt = 0; attempt < 16; ++attempt) {
                    Meteor cand{};
                    cand.spawnedMs = nowMs;
                    cand.durationMs = 1100 + static_cast<int64_t>(rngUnit(state.rng) * 650.0f);
                    cand.azimuth = -kPi + rngUnit(state.rng) * kTau;
                    cand.elevation = 0.27f + rngUnit(state.rng) * 1.05f;
                    const float dir = rngUnit(state.rng) < 0.5f ? -1.0f : 1.0f;
                    cand.travelAzimuth = dir * (0.20f + rngUnit(state.rng) * 0.17f);
                    cand.travelElevation = -(0.08f + rngUnit(state.rng) * 0.10f);
                    cand.brightness = 0.78f + rngUnit(state.rng) * 0.22f;
                    if (pointInView(meteorPos(cand, 0.15f), mvp) || pointInView(meteorPos(cand, 0.75f), mvp)) {
                        slot = cand;
                        break;
                    }
                }
                break;
            }
        }
        state.nextSpawnMs = nowMs + 650 + static_cast<int64_t>(rngUnit(state.rng) * 750.0f);
    }

    for (const Meteor& m : state.slots) {
        if (!m.spawnedMs || m.durationMs <= 0) continue;
        const int64_t age = nowMs - m.spawnedMs;
        if (age < 0 || age >= m.durationMs) continue;
        const float progress = static_cast<float>(age) / static_cast<float>(m.durationMs);
        const float fade = smoothStep(0.0f, 0.09f, progress) * smoothStep(0.0f, 0.27f, 1.0f - progress);
        const float tail = std::max(0.0f, progress - 0.36f);
        std::array<std::pair<Vec3, Vec3>, kMeteorSegments + 1> ribbon{};
        for (int i = 0; i <= kMeteorSegments; ++i) {
            const float u = static_cast<float>(i) / static_cast<float>(kMeteorSegments);
            const float t = tail + (progress - tail) * u;
            const Vec3 pos = meteorPos(m, t);
            const Vec3 tan = norm(sub(meteorPos(m, std::min(1.0f, t + 0.01f)),
                                      meteorPos(m, std::max(0.0f, t - 0.01f))));
            ribbon[i] = {pos, norm(cross(pos, tan))};
        }
        const auto emitRibbon = [&](float halfWidth, Rgb color, float opacity) {
            std::array<SkyVertex, kMeteorSegments + 1> left{}, right{};
            for (int i = 0; i <= kMeteorSegments; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(kMeteorSegments);
                const float w = halfWidth * (0.55f + 0.45f * u);
                const float a = opacity * fade * nightFactor * m.brightness * u * u;
                left[i] = plainVertex(add(ribbon[i].first, mul(ribbon[i].second, w)), color, a);
                right[i] = plainVertex(sub(ribbon[i].first, mul(ribbon[i].second, w)), color, a);
            }
            for (int i = 0; i < kMeteorSegments; ++i)
                appendQuad(out, left[i], right[i], left[i + 1], right[i + 1], mvp);
        };
        emitRibbon(0.37f, {0.25f, 0.69f, 1.0f}, 0.33f);
        emitRibbon(0.11f, {0.90f, 0.98f, 1.0f}, 0.88f);
        const Vec3 center = meteorPos(m, progress);
        const Vec3 tan = norm(sub(meteorPos(m, std::min(1.0f, progress + 0.01f)),
                                  meteorPos(m, std::max(0.0f, progress - 0.01f))));
        const Vec3 side = norm(cross(center, tan));
        const SkyVertex core = plainVertex(center, {1.0f, 1.0f, 1.0f}, fade * nightFactor * m.brightness);
        const Rgb halo{0.52f, 0.86f, 1.0f};
        const SkyVertex f = plainVertex(add(center, mul(tan, 0.55f)), halo, 0.0f);
        const SkyVertex r = plainVertex(sub(center, mul(tan, 0.55f)), halo, 0.0f);
        const SkyVertex l = plainVertex(add(center, mul(side, 0.55f)), halo, 0.0f);
        const SkyVertex ri = plainVertex(sub(center, mul(side, 0.55f)), halo, 0.0f);
        appendTri(out, core, f, l, mvp);
        appendTri(out, core, l, r, mvp);
        appendTri(out, core, r, ri, mvp);
        appendTri(out, core, ri, f, mvp);
    }
}

thread_local MeteorState meteors;
thread_local std::vector<SkyVertex> skyVertices;

} // namespace

void WorldBatch::drawNightSky(const game::CameraSnapshot::View& camera, uint64_t world,
                              float brightness, int64_t nowMs) {
    const float nightFactor = std::clamp(brightness, 0.0f, 1.0f);
    if (nightFactor < 0.01f) return;
    selectContext();
    skyVertices.clear();
    if (skyVertices.capacity() < kMaxSkyVertices) skyVertices.reserve(kMaxSkyVertices);
    const float seconds = static_cast<float>((nowMs % 6000000LL) * 0.001);
    const auto periodMs = static_cast<int64_t>(kAuroraPeriodSeconds * 1000.0f);
    const float auroraSeconds = static_cast<float>((nowMs % periodMs) * 0.001);
    const float* mvp = camera.matrix.data();
    appendStars(skyVertices, seconds, nightFactor, mvp);
    appendAurora(skyVertices, auroraSeconds, nightFactor, mvp);
    updateAndAppendMeteors(meteors, world, nowMs, nightFactor, mvp, skyVertices);
    if (skyVertices.empty()) return;

    const Pass pass;
    if (!skyProgram) skyProgram = linkProgram(skyVertexShader, skyFragmentShader);
    if (!skyArray) {
        glGenVertexArrays(1, &skyArray);
        glGenBuffers(1, &skyBuffer);
        glBindVertexArray(skyArray);
        glBindBuffer(GL_ARRAY_BUFFER, skyBuffer);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(SkyVertex),
            reinterpret_cast<const void*>(offsetof(SkyVertex, x)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(SkyVertex),
            reinterpret_cast<const void*>(offsetof(SkyVertex, r)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(SkyVertex),
            reinterpret_cast<const void*>(offsetof(SkyVertex, u)));
    }
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    glDisable(GL_SAMPLE_COVERAGE);
    glUseProgram(skyProgram);
    glUniformMatrix4fv(glGetUniformLocation(skyProgram, "uMvp"), 1, GL_FALSE, mvp);
    glUniform1f(glGetUniformLocation(skyProgram, "uAuroraTime"), auroraSeconds);
    glBindVertexArray(skyArray);
    glBindBuffer(GL_ARRAY_BUFFER, skyBuffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(skyVertices.size() * sizeof(SkyVertex)),
        skyVertices.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(skyVertices.size()));
}

}
