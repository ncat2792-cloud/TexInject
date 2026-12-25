#include "WorldBatch.h"
#include "Pass.h"
#include "ShaderProgram.h"
#include <GLES3/gl3.h>
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace infinite::render {
namespace {

constexpr int dissolvePrevWidth = 960;
constexpr int dissolvePrevHeight = 540;
constexpr int dissolveAtlasWidth = 1024;
constexpr int dissolveAtlasHeight = 512;
constexpr int dissolveTileSize = 256;
constexpr size_t dissolveAtlasCols = 4;

constexpr char dissolveMeshVertex[] = R"GLSL(#version 300 es
precision highp float;
layout(location=0) in vec3 inPos;
layout(location=1) in vec3 inNormal;
layout(location=2) in vec2 inUv;
layout(location=3) in vec4 inTint;
layout(location=4) in float inUseAtlas;
layout(location=5) in float inFracture;
uniform mat4 transform;
out vec3 vNormal;
out vec2 vUv;
out vec4 vTint;
out float vUseAtlas;
out float vFracture;
void main() {
    gl_Position = transform * vec4(inPos, 1.0);
    vNormal = inNormal;
    vUv = inUv;
    vTint = inTint;
    vUseAtlas = inUseAtlas;
    vFracture = inFracture;
}
)GLSL";

constexpr char dissolveMeshFragment[] = R"GLSL(#version 300 es
precision highp float;
uniform sampler2D dissolveAtlas;
in vec3 vNormal;
in vec2 vUv;
in vec4 vTint;
in float vUseAtlas;
in float vFracture;
out vec4 pixel;
void main() {
    if (vTint.a < 0.05) discard;
    vec3 n = normalize(vNormal);
    float dirLight = 0.68 + 0.32 * abs(dot(n, normalize(vec3(0.32, 0.88, 0.28))));
    vec3 baseColor;
    if (vUseAtlas > 0.5) {
        vec3 sampled = texture(dissolveAtlas, vUv).rgb;
        // Preserve crisp true pre-death mob texture during hold and rich shaded colors while shattering.
        float facetMix = clamp(vFracture * 2.0, 0.0, 0.65);
        baseColor = sampled * mix(1.0, 0.82 + 0.24 * dirLight, facetMix);
        vec3 finalRgb = mix(baseColor, vTint.rgb * 1.08, clamp(vFracture * 0.16, 0.0, 0.18));
        pixel = vec4(finalRgb, vTint.a);
    } else {
        baseColor = vTint.rgb * dirLight;
        vec3 finalRgb = mix(baseColor, vTint.rgb * 1.15, clamp(vFracture * 0.35, 0.0, 0.45));
        pixel = vec4(finalRgb, vTint.a);
    }
}
)GLSL";

} // namespace

void WorldBatch::ensureDissolveTargets() {
    if (dissolvePrevTex && dissolveAtlasTex) return;
    glActiveTexture(GL_TEXTURE0);

    if (!dissolvePrevTex) {
        glGenTextures(1, &dissolvePrevTex);
        glBindTexture(GL_TEXTURE_2D, dissolvePrevTex);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, dissolvePrevWidth, dissolvePrevHeight);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        if (!dissolvePrevFbo) glGenFramebuffers(1, &dissolvePrevFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dissolvePrevFbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dissolvePrevTex, 0);
        if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            glDeleteTextures(1, &dissolvePrevTex);
            dissolvePrevTex = 0;
            throw Error("render_dissolve", "无法创建死亡消散历史帧缓存");
        }
    }

    if (!dissolveAtlasTex) {
        glGenTextures(1, &dissolveAtlasTex);
        glBindTexture(GL_TEXTURE_2D, dissolveAtlasTex);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, dissolveAtlasWidth, dissolveAtlasHeight);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        if (!dissolveAtlasFbo) glGenFramebuffers(1, &dissolveAtlasFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dissolveAtlasFbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dissolveAtlasTex, 0);
        if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            glDeleteTextures(1, &dissolveAtlasTex);
            dissolveAtlasTex = 0;
            throw Error("render_dissolve", "无法创建死亡消散贴图缓存");
        }
    }
}

void WorldBatch::captureDissolveHistory(const Viewport& viewport) {
    selectContext();
    const Pass pass;
    ensureDissolveTargets();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, pass.draw);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dissolvePrevFbo);
    glBlitFramebuffer(viewport[0], viewport[1], viewport[0] + viewport[2], viewport[1] + viewport[3],
        0, 0, dissolvePrevWidth, dissolvePrevHeight, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    dissolveHistoryReady = true;
}

void WorldBatch::captureDissolveTile(size_t slot, const std::array<float, 4>& uvRect) {
    if (!dissolveHistoryReady || !dissolvePrevFbo || !dissolveAtlasFbo) return;
    selectContext();
    const Pass pass;
    const int sx0 = std::clamp(static_cast<int>(std::floor(uvRect[0] * dissolvePrevWidth)), 0, dissolvePrevWidth - 1);
    const int sy0 = std::clamp(static_cast<int>(std::floor(uvRect[1] * dissolvePrevHeight)), 0, dissolvePrevHeight - 1);
    const int sx1 = std::clamp(static_cast<int>(std::ceil(uvRect[2] * dissolvePrevWidth)), sx0 + 1, dissolvePrevWidth);
    const int sy1 = std::clamp(static_cast<int>(std::ceil(uvRect[3] * dissolvePrevHeight)), sy0 + 1, dissolvePrevHeight);
    const int dx0 = static_cast<int>(slot % dissolveAtlasCols) * dissolveTileSize;
    const int dy0 = static_cast<int>(slot / dissolveAtlasCols) * dissolveTileSize;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, dissolvePrevFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dissolveAtlasFbo);
    glBlitFramebuffer(sx0, sy0, sx1, sy1, dx0, dy0, dx0 + dissolveTileSize, dy0 + dissolveTileSize,
        GL_COLOR_BUFFER_BIT, GL_NEAREST);
}

void WorldBatch::drawDissolveMeshes(const game::CameraSnapshot::View& camera,
    const std::vector<DissolveVertex>& vertices, const Viewport& viewport) {
    if (vertices.empty()) return;
    selectContext();
    const Pass pass;
    ensureDissolveTargets();
    if (!dissolveMeshProgram) dissolveMeshProgram = linkProgram(dissolveMeshVertex, dissolveMeshFragment);
    if (!dissolveArray) {
        glGenVertexArrays(1, &dissolveArray);
        glBindVertexArray(dissolveArray);
        glGenBuffers(1, &dissolveBuffer);
        glBindBuffer(GL_ARRAY_BUFFER, dissolveBuffer);
        constexpr GLsizei stride = sizeof(DissolveVertex);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride,
            reinterpret_cast<const void*>(offsetof(DissolveVertex, position)));
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride,
            reinterpret_cast<const void*>(offsetof(DissolveVertex, normal)));
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride,
            reinterpret_cast<const void*>(offsetof(DissolveVertex, uv)));
        glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride,
            reinterpret_cast<const void*>(offsetof(DissolveVertex, tint)));
        glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, stride,
            reinterpret_cast<const void*>(offsetof(DissolveVertex, useAtlas)));
        glVertexAttribPointer(5, 1, GL_FLOAT, GL_FALSE, stride,
            reinterpret_cast<const void*>(offsetof(DissolveVertex, fracture)));
        for (GLuint idx = 0; idx < 6; ++idx) glEnableVertexAttribArray(idx);
    }

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, pass.draw);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_TRUE);

    glUseProgram(dissolveMeshProgram);
    glUniformMatrix4fv(glGetUniformLocation(dissolveMeshProgram, "transform"), 1, GL_FALSE, camera.matrix.data());
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, dissolveAtlasTex);
    glBindSampler(0, 0);
    glUniform1i(glGetUniformLocation(dissolveMeshProgram, "dissolveAtlas"), 0);

    glBindVertexArray(dissolveArray);
    glBindBuffer(GL_ARRAY_BUFFER, dissolveBuffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(DissolveVertex)),
        vertices.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertices.size()));
}

}
