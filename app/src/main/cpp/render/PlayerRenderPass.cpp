#include "WorldBatch.h"
#include "Pass.h"
#include "ShaderProgram.h"
#include "services/PlayerRender.h"
#include <GLES3/gl3.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace infinite::render {
namespace {

constexpr int waveRadius = 6;
constexpr int waveDiameter = 2 * waveRadius;
constexpr double waveHeightOffset = 0.012;
constexpr size_t batchVertices = 3072;

struct Clip {
    float x = 0, y = 0, z = 0, w = 1;
};

struct PlayerVertex {
    Clip pos;
    float distance;
    float alpha;
    float glow;
};

constexpr const char* playerVertexShader = R"(#version 300 es
layout(location=0) in vec4 pos;
layout(location=1) in vec3 style;
out highp float screenDistance;
flat out mediump vec2 paint;
void main() {
    gl_Position = pos;
    screenDistance = style.x * pos.w;
    paint = style.yz;
}
)";

constexpr const char* playerFragmentShader = R"(#version 300 es
precision highp float;
in float screenDistance;
flat in mediump vec2 paint;
uniform vec4 u_style;
out vec4 color;
void main() {
    float d = abs(screenDistance * gl_FragCoord.w);
    float core = 1.0 - smoothstep(0.55, 1.45, d);
    float halo = 0.0;
    if (paint.y > 0.0) {
        halo = 0.42 * exp2(-3.04 * d / paint.y) * (1.0 - smoothstep(0.65 * paint.y, paint.y, d));
    }
    color = vec4(u_style.rgb, paint.x * max(core, halo * u_style.a));
}
)";

float smoothUnit(float value) {
    const float t = std::clamp(value, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float effectOpacity(int64_t ageMs) {
    if (ageMs < 0 || ageMs >= PlayerRender::lifetimeMs) return 0.0f;
    return 1.0f - smoothUnit(static_cast<float>(ageMs) / static_cast<float>(PlayerRender::lifetimeMs));
}

float tileOpacity(int dx, int dz, int64_t ageMs, float centerX, float centerZ) {
    const float x = static_cast<float>(dx) + 0.5f - centerX;
    const float z = static_cast<float>(dz) + 0.5f - centerZ;
    const float distSq = x * x + z * z;
    if (distSq >= static_cast<float>(waveRadius * waveRadius) || ageMs < 0 || ageMs >= PlayerRender::lifetimeMs)
        return 0.0f;
    const bool center = (dx == -1 || dx == 0) && (dz == -1 || dz == 0);
    constexpr float centerDist = 0.70710678f;
    constexpr float msPerBlock = (0.5f * PlayerRender::lifetimeMs) / (waveRadius - centerDist);
    const float start = center ? 0.0f : (std::sqrt(distSq) - centerDist) * msPerBlock;
    const float local = static_cast<float>(ageMs) - start;
    const float reveal = center ? 1.0f : smoothUnit(local / 155.0f);
    return reveal * (1.0f - smoothUnit((local - 105.0f) / 495.0f)) * effectOpacity(ageMs);
}

Clip transformClip(const float mvp[16], double x, double y, double z) {
    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);
    const float fz = static_cast<float>(z);
    return {
        mvp[0] * fx + mvp[4] * fy + mvp[8] * fz + mvp[12],
        mvp[1] * fx + mvp[5] * fy + mvp[9] * fz + mvp[13],
        mvp[2] * fx + mvp[6] * fy + mvp[10] * fz + mvp[14],
        mvp[3] * fx + mvp[7] * fy + mvp[11] * fz + mvp[15]
    };
}

bool clipSegment(Clip& a, Clip& b) {
    constexpr float nearEps = 1e-4f;
    const auto clipPlane = [](Clip& p0, Clip& p1, float d0, float d1) {
        if (d0 < 0.0f && d1 < 0.0f) return false;
        if (d0 < 0.0f || d1 < 0.0f) {
            const float t = d0 / (d0 - d1);
            const Clip mid{
                p0.x + (p1.x - p0.x) * t, p0.y + (p1.y - p0.y) * t,
                p0.z + (p1.z - p0.z) * t, p0.w + (p1.w - p0.w) * t
            };
            if (d0 < 0.0f) p0 = mid;
            else p1 = mid;
        }
        return true;
    };
    if (!clipPlane(a, b, a.w - nearEps, b.w - nearEps)) return false;
    return clipPlane(a, b, a.z + a.w, b.z + b.w);
}

struct PlayerBatch {
    const float* mvp;
    std::array<float, 3> origin;
    float width, height, haloRadius, waveOpacity;
    std::array<PlayerVertex, batchVertices>& buffer;
    size_t used = 0;

    void flush() {
        if (!used) return;
        glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(used * sizeof(PlayerVertex)), buffer.data());
        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(used));
        used = 0;
    }

    Clip project(const std::array<float, 3>& p) const {
        return transformClip(mvp, static_cast<double>(origin[0]) + p[0],
            static_cast<double>(origin[1]) + p[1], static_cast<double>(origin[2]) + p[2]);
    }

    void quad(const PlayerVertex& a, const PlayerVertex& b, const PlayerVertex& c, const PlayerVertex& d) {
        if (used + 6 > batchVertices) flush();
        buffer[used++] = a;
        buffer[used++] = b;
        buffer[used++] = c;
        buffer[used++] = a;
        buffer[used++] = c;
        buffer[used++] = d;
    }

    void face(const std::array<std::array<float, 3>, 4>& f, float alpha) {
        const Clip p0 = project(f[0]), p1 = project(f[1]), p2 = project(f[2]), p3 = project(f[3]);
        if (p0.w <= 1e-4f || p1.w <= 1e-4f || p2.w <= 1e-4f || p3.w <= 1e-4f) return;
        quad({p0, 0.0f, alpha, 0.0f}, {p1, 0.0f, alpha, 0.0f},
             {p2, 0.0f, alpha, 0.0f}, {p3, 0.0f, alpha, 0.0f});
    }

    void edge(const std::array<float, 3>& p, const std::array<float, 3>& q, float alpha, bool glow) {
        Clip a = project(p), b = project(q);
        if (!clipSegment(a, b)) return;
        const float dx = (b.x / b.w - a.x / a.w) * width;
        const float dy = (b.y / b.w - a.y / a.w) * height;
        const float length = std::hypot(dx, dy);
        if (length < 0.01f) return;
        const float radius = glow ? haloRadius : 1.45f;
        const float nx = -2.0f * dy / (width * length);
        const float ny = 2.0f * dx / (height * length);
        const auto side = [&](Clip v, float d) {
            v.x += nx * d * v.w;
            v.y += ny * d * v.w;
            return PlayerVertex{v, d, alpha, glow ? radius : 0.0f};
        };
        quad(side(a, -radius), side(a, radius), side(b, radius), side(b, -radius));
    }
};

void drawWave(PlayerBatch& batch, const PlayerRender::Effect& effect,
              const std::array<float, 3>& eye, int64_t ageMs) {
    const int anchorX = static_cast<int>(std::floor(static_cast<double>(effect.feet[0]) + 0.5));
    const int anchorZ = static_cast<int>(std::floor(static_cast<double>(effect.feet[2]) + 0.5));
    const float centerX = effect.feet[0] - static_cast<float>(anchorX);
    const float centerZ = effect.feet[2] - static_cast<float>(anchorZ);
    batch.origin = {
        static_cast<float>(static_cast<double>(anchorX) - eye[0]),
        static_cast<float>(static_cast<double>(effect.feet[1]) - eye[1] + waveHeightOffset),
        static_cast<float>(static_cast<double>(anchorZ) - eye[2])
    };
    float cells[waveDiameter + 2][waveDiameter + 2]{};
    for (int x = 0; x < waveDiameter; ++x) {
        for (int z = 0; z < waveDiameter; ++z) {
            const float alpha = batch.waveOpacity *
                tileOpacity(x - waveRadius, z - waveRadius, ageMs, centerX, centerZ);
            cells[x + 1][z + 1] = alpha;
            if (alpha <= 0.0f) continue;
            const float i = static_cast<float>(x - waveRadius);
            const float j = static_cast<float>(z - waveRadius);
            batch.face({std::array<float, 3>{i, 0, j}, {i, 0, j + 1}, {i + 1, 0, j + 1}, {i + 1, 0, j}},
                0.16f * alpha);
        }
    }
    for (int x = 0; x <= waveDiameter; ++x) {
        for (int z = 0; z <= waveDiameter; ++z) {
            const float i = static_cast<float>(x - waveRadius);
            const float j = static_cast<float>(z - waveRadius);
            const float alongX = std::max(cells[x + 1][z], cells[x + 1][z + 1]);
            const float alongZ = std::max(cells[x][z + 1], cells[x + 1][z + 1]);
            if (alongX > 0.0f) batch.edge({i, 0, j}, {i + 1, 0, j}, 0.82f * alongX, false);
            if (alongZ > 0.0f) batch.edge({i, 0, j}, {i, 0, j + 1}, 0.82f * alongZ, false);
        }
    }
}

} // namespace

void WorldBatch::drawPlayerEffects(const game::CameraSnapshot::View& camera,
                                   const PlayerRender::RenderFrame& frame,
                                   PlayerRender::Clock::time_point now,
                                   const Viewport& viewport) {
    if (frame.effects.empty() || viewport[2] <= 0 || viewport[3] <= 0) return;
    selectContext();
    const Pass pass;
    if (!playerEffectsProgram) playerEffectsProgram = linkProgram(playerVertexShader, playerFragmentShader);
    if (!playerEffectsArray) {
        glGenVertexArrays(1, &playerEffectsArray);
        glGenBuffers(1, &playerEffectsBuffer);
        glBindVertexArray(playerEffectsArray);
        glBindBuffer(GL_ARRAY_BUFFER, playerEffectsBuffer);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(batchVertices * sizeof(PlayerVertex)),
            nullptr, GL_STREAM_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(PlayerVertex), nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(PlayerVertex),
            reinterpret_cast<const void*>(offsetof(PlayerVertex, distance)));
    }
    glUseProgram(playerEffectsProgram);
    glBindVertexArray(playerEffectsArray);
    glBindBuffer(GL_ARRAY_BUFFER, playerEffectsBuffer);
    const float r = static_cast<float>((frame.color >> 16U) & 0xffU) / 255.0f;
    const float g = static_cast<float>((frame.color >> 8U) & 0xffU) / 255.0f;
    const float b = static_cast<float>(frame.color & 0xffU) / 255.0f;
    glUniform4f(glGetUniformLocation(playerEffectsProgram, "u_style"), r, g, b, frame.glow);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    std::array<PlayerVertex, batchVertices> staging{};
    PlayerBatch batch{camera.matrix.data(), {}, static_cast<float>(viewport[2]), static_cast<float>(viewport[3]),
        frame.haloRadiusPx, frame.wave, staging};
    for (const PlayerRender::Effect& effect : frame.effects) {
        const int64_t ageMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - effect.born).count();
        const float alpha = effectOpacity(ageMs);
        if (alpha <= 0.0f) continue;
        if (effect.jump && batch.waveOpacity > 0.0f) drawWave(batch, effect, camera.eye, ageMs);
        if (!effect.pose) continue;
        for (size_t axis = 0; axis < 3; ++axis) batch.origin[axis] = effect.pose->eye[axis] - camera.eye[axis];
        if (frame.fill > 0.0f) {
            for (const auto& face : effect.pose->faces) batch.face(face, 0.082f * alpha * frame.fill);
        }
        for (const auto& edge : effect.pose->edges) batch.edge(edge[0], edge[1], 0.86f * alpha, true);
    }
    batch.flush();
}

}
