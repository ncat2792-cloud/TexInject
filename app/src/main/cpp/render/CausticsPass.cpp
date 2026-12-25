#include "WorldBatch.h"
#include "Pass.h"
#include "ShaderProgram.h"
#include "game/UnderwaterCaustics.h"
#include <GLES3/gl3.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace infinite::render {
namespace {

constexpr size_t kMaxCausticVertices = 8192;
constexpr float kMaxDistSq = 42.0f * 42.0f;

struct CVertex {
    float x, y, z;
    float patternX, patternZ;
    float kind, strength, seed;
};

constexpr const char* causticsVertexShader = R"(#version 300 es
precision highp float;
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec2 aPatternPosition;
layout(location = 2) in vec3 aEffect;
uniform mat4 uMvp;
out vec2 vPatternPosition;
out vec3 vRelativePosition;
out float vStrength;
flat out vec2 vEffect;
void main() {
    gl_Position = uMvp * vec4(aPosition, 1.0);
    vPatternPosition = aPatternPosition;
    vRelativePosition = aPosition;
    vStrength = aEffect.y;
    vEffect = aEffect.xz;
}
)";

constexpr const char* causticsFragmentShader = R"(#version 300 es
precision highp float;
in vec2 vPatternPosition;
in vec3 vRelativePosition;
in float vStrength;
flat in vec2 vEffect;
uniform float uTime;
uniform float uFloorLight;
uniform vec2 uPatternDrift;
out vec4 fragColor;
void main() {
    if (vEffect.x > 0.5) {
        float depth = vPatternPosition.y;
        float centre = 0.075 * sin(depth * 7.0 + uTime * 0.23 + vEffect.y);
        float across = abs(vPatternPosition.x - centre);
        float feather = (1.0 - smoothstep(0.65, 1.0, across)) * exp(-across * across * 2.5);
        float endFade = smoothstep(0.0, 0.075, depth) * (1.0 - smoothstep(0.78, 1.0, depth));
        float modulation = 0.84 + 0.16 * sin(depth * 5.0 + uTime * 0.38 + vEffect.y);
        float narrow = exp(-across * across * 8.0);
        float strandX = vPatternPosition.x + 0.26;
        float strand = exp(-strandX * strandX * 22.0);
        float alpha = (0.018 + narrow * 0.040 + strand * 0.015) * feather * endFade * modulation * vStrength;
        vec3 color = mix(vec3(0.81, 0.93, 0.86), vec3(0.56, 0.76, 0.75), depth);
        if (alpha < 0.001) discard;
        fragColor = vec4(color, alpha);
        return;
    }
    const float f = 6.2831853 / 64.0;
    float rangeFade = clamp((14.0 - length(vRelativePosition.xz)) / 3.0, 0.0, 1.0);
    float strength = rangeFade * exp(-max(0.0, vStrength) * 0.034) * uFloorLight;
    vec2 p = vPatternPosition + uPatternDrift * max(0.0, vStrength);
    vec2 q = p + 0.34 * vec2(
            sin(dot(p, vec2(5.0, 9.0) * f) - uTime * 0.48),
            sin(dot(p, vec2(8.0, -4.0) * f) + uTime * 0.39));
    float a = cos(dot(q, vec2(18.0, 8.0) * f) - uTime * 1.04);
    float b = cos(dot(q, vec2(-9.0, 21.0) * f) + uTime * 0.76);
    float c = cos(dot(q, vec2(25.0, -13.0) * f) - uTime * 0.91);
    float d = cos(dot(q, vec2(7.0, 11.0) * f) + uTime * 0.55);
    float hxx = 0.45 * a + 0.18 * b + 0.30 * c + 0.14 * d;
    float hzz = 0.18 * a + 0.48 * b + 0.22 * c + 0.14 * d;
    float hxz = 0.20 * a - 0.23 * b - 0.19 * c + 0.07 * d;
    float determinant = (1.0 - 0.90 * hxx) * (1.0 - 0.90 * hzz) - 0.81 * hxz * hxz;
    float convergence = determinant - 0.32;
    float focus = exp(-convergence * convergence * 16.0);
    float halo = exp(-convergence * convergence * 3.0);
    float broad = 0.74 + 0.26 * sin(dot(p, vec2(3.0, -5.0) * f) + uTime * 0.32);
    float shimmer = 0.94 + 0.06 * sin(dot(p, vec2(7.0, 5.0) * f) + uTime * 0.66);
    float alpha = (focus * 0.170 + halo * 0.022) * broad * shimmer * strength;
    if (alpha < 0.0015) discard;
    fragColor = vec4(vec3(0.73, 0.86, 0.79), alpha);
}
)";

float relCell(int32_t coord, float cam) { return static_cast<float>(static_cast<double>(coord) - cam); }
float wrapCoord(int32_t coord) { return static_cast<float>(((coord % 64) + 64) % 64); }
uint32_t hashVal(uint32_t v) {
    v ^= v >> 16U; v *= 0x7feb352dU; v ^= v >> 15U; v *= 0x846ca68bU;
    return v ^ (v >> 16U);
}
float unitVal(uint32_t v) { return static_cast<float>(hashVal(v) & 0x00ffffffU) / 16777216.0f; }

std::array<float, 3> billboardSide(const std::array<float, 3>& axis, float vx, float vy, float vz) {
    std::array<float, 3> side{axis[1] * vz - axis[2] * vy, axis[2] * vx - axis[0] * vz, axis[0] * vy - axis[1] * vx};
    float sq = side[0] * side[0] + side[1] * side[1] + side[2] * side[2];
    if (!std::isfinite(sq) || sq < 1e-5f) {
        const std::array<float, 3> ref = std::fabs(axis[1]) > 0.9f
            ? std::array<float, 3>{1.0f, 0.0f, 0.0f} : std::array<float, 3>{0.0f, 1.0f, 0.0f};
        side = {axis[1] * ref[2] - axis[2] * ref[1], axis[2] * ref[0] - axis[0] * ref[2],
                axis[0] * ref[1] - axis[1] * ref[0]};
        sq = side[0] * side[0] + side[1] * side[1] + side[2] * side[2];
    }
    const float inv = sq > 1e-8f ? 1.0f / std::sqrt(sq) : 1.0f;
    return {side[0] * inv, side[1] * inv, side[2] * inv};
}

void pushCQuad(std::vector<CVertex>& out, const CVertex& a, const CVertex& b, const CVertex& c, const CVertex& d) {
    if (out.size() + 6 > kMaxCausticVertices) return;
    out.push_back(a); out.push_back(b); out.push_back(c);
    out.push_back(c); out.push_back(b); out.push_back(d);
}

thread_local std::vector<CVertex> causticVertices;

} // namespace

void WorldBatch::drawUnderwaterScene(const game::CameraSnapshot::View& camera,
                                     const game::UnderwaterCaustics::Scene& scene, int64_t nowMs) {
    const float floorLight = std::clamp(scene.daylight, 0.0f, 1.0f) * (scene.directSun ? 1.0f : 0.55f);
    if (floorLight <= 0.001f && scene.shafts.empty()) return;
    selectContext();
    causticVertices.clear();
    if (causticVertices.capacity() < 4096) causticVertices.reserve(4096);

    for (const auto& patch : scene.patches) {
        if (floorLight <= 0.001f || causticVertices.size() + 6 > kMaxCausticVertices) break;
        const float left = relCell(patch.x, camera.eye[0]);
        const float nearZ = relCell(patch.z, camera.eye[2]);
        const float y = patch.bottomY - camera.eye[1];
        const float dx = left + 0.5f, dz = nearZ + 0.5f;
        if (dx * dx + y * y + dz * dz > kMaxDistSq) continue;
        const float waterDepth = std::max(0.0f, patch.surfaceY - patch.bottomY);
        const float px = wrapCoord(patch.x), pz = wrapCoord(patch.z);
        pushCQuad(causticVertices,
            {left, y, nearZ, px, pz, 0.0f, waterDepth, 0.0f},
            {left + 1.0f, y, nearZ, px + 1.0f, pz, 0.0f, waterDepth, 0.0f},
            {left, y, nearZ + 1.0f, px, pz + 1.0f, 0.0f, waterDepth, 0.0f},
            {left + 1.0f, y, nearZ + 1.0f, px + 1.0f, pz + 1.0f, 0.0f, waterDepth, 0.0f});
    }

    if (scene.directSun && scene.daylight > 0.05f) {
        for (const auto& shaft : scene.shafts) {
            if (causticVertices.size() + 6 > kMaxCausticVertices) break;
            const float dy = shaft.bottomY - shaft.surfaceY;
            const float len = std::sqrt(shaft.deltaX * shaft.deltaX + dy * dy + shaft.deltaZ * shaft.deltaZ);
            if (len < 0.5f || len > 24.5f || dy >= 0.0f) continue;
            const std::array<float, 3> axis{shaft.deltaX / len, dy / len, shaft.deltaZ / len};
            const float rx = relCell(shaft.x, camera.eye[0]);
            const float rz = relCell(shaft.z, camera.eye[2]);
            const float midX = rx + shaft.startX + shaft.deltaX * 0.5f;
            const float midY = shaft.surfaceY - camera.eye[1] + dy * 0.5f;
            const float midZ = rz + shaft.startZ + shaft.deltaZ * 0.5f;
            const float hDist = std::hypot(midX, midZ);
            const float rangeFade = std::clamp((14.0f - hDist) / 3.0f, 0.0f, 1.0f);
            const float depthAbsorb = std::exp(-std::max(0.0f, shaft.surfaceY - camera.eye[1]) * 0.034f);
            const float strength = rangeFade * depthAbsorb * std::min(1.0f, len / 2.0f) *
                std::min(1.0f, scene.daylight);
            if (strength <= 0.025f) continue;
            const auto right = billboardSide(axis, -midX, -midY, -midZ);
            const uint32_t seed = hashVal(static_cast<uint32_t>(shaft.x) * 0x9e3779b9U ^
                                          static_cast<uint32_t>(shaft.z) * 0x85ebca6bU);
            const float phase = unitVal(seed + 97U) * 6.2831853f;
            const auto pt = [&](float t, float side) -> CVertex {
                const float w = shaft.halfWidth * (0.40f + t * 0.60f);
                return {rx + shaft.startX + shaft.deltaX * t + side * right[0] * w,
                        shaft.surfaceY - camera.eye[1] + dy * t + side * right[1] * w,
                        rz + shaft.startZ + shaft.deltaZ * t + side * right[2] * w,
                        side, t, 1.0f, strength, phase};
            };
            pushCQuad(causticVertices, pt(0, -1), pt(0, 1), pt(1, -1), pt(1, 1));
        }
    }

    if (causticVertices.empty()) return;
    const Pass pass;
    if (!causticsProgram) causticsProgram = linkProgram(causticsVertexShader, causticsFragmentShader);
    if (!causticsArray) {
        glGenVertexArrays(1, &causticsArray);
        glGenBuffers(1, &causticsBuffer);
        glBindVertexArray(causticsArray);
        glBindBuffer(GL_ARRAY_BUFFER, causticsBuffer);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(CVertex),
            reinterpret_cast<const void*>(offsetof(CVertex, x)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(CVertex),
            reinterpret_cast<const void*>(offsetof(CVertex, patternX)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(CVertex),
            reinterpret_cast<const void*>(offsetof(CVertex, kind)));
    }
    const float seconds = static_cast<float>((nowMs % 3600000LL) * 0.001);
    const float driftX = scene.directSun ? -scene.sunTravel[0] * 0.58f : 0.0f;
    const float driftZ = scene.directSun ? -scene.sunTravel[2] * 0.58f : 0.0f;
    glUseProgram(causticsProgram);
    glUniformMatrix4fv(glGetUniformLocation(causticsProgram, "uMvp"), 1, GL_FALSE, camera.matrix.data());
    glUniform1f(glGetUniformLocation(causticsProgram, "uTime"), seconds);
    glUniform1f(glGetUniformLocation(causticsProgram, "uFloorLight"), floorLight);
    glUniform2f(glGetUniformLocation(causticsProgram, "uPatternDrift"), driftX, driftZ);
    glBindVertexArray(causticsArray);
    glBindBuffer(GL_ARRAY_BUFFER, causticsBuffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(causticVertices.size() * sizeof(CVertex)),
        causticVertices.data(), GL_STREAM_DRAW);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(causticVertices.size()));
}

}
