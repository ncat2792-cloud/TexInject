#include "WorldBatch.h"
#include "Pass.h"
#include "ShaderProgram.h"
#include <GLES3/gl3.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace infinite::render {
namespace {

struct ModelVertex {
    float x, y, z;
    float u, v;
    float id;
};

struct SkinBatch {
    GLuint texture;
    GLint firstVertex;
    GLsizei vertexCount;
};

constexpr char maskVertex[] = R"GLSL(#version 300 es
precision highp float;
layout(location=0) in vec3 position;
layout(location=1) in vec2 uv;
layout(location=2) in float entityId;
uniform mat4 transform;
out vec2 fragUv;
out float fragId;
void main() {
    gl_Position = transform * vec4(position, 1.0);
    fragUv = uv;
    fragId = entityId;
}
)GLSL";

constexpr char maskFragment[] = R"GLSL(#version 300 es
precision highp float;
uniform highp sampler2D sceneDepth;
uniform sampler2D skinTex;
uniform int useDepth;
uniform int useSkin;
uniform float depthBias;
in vec2 fragUv;
in float fragId;
out vec4 pixel;
void main() {
    if (useSkin != 0) {
        float skinAlpha = texture(skinTex, fragUv).a;
        if (skinAlpha < 0.1) discard;
    }
    if (useDepth != 0) {
        float sceneZ = texelFetch(sceneDepth, ivec2(gl_FragCoord.xy), 0).r;
        if (gl_FragCoord.z > sceneZ + depthBias) discard;
    }
    pixel = vec4(fragId, 0.0, 0.0, 1.0);
}
)GLSL";

constexpr char fullscreenVertex[] = R"GLSL(#version 300 es
precision highp float;
void main() {
    const vec2 corners[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));
    gl_Position = vec4(corners[gl_VertexID], 0.0, 1.0);
}
)GLSL";

// Separable Pass 1: horizontal exact distance from each pixel to nearest entity mask pixel on the same row.
constexpr char horizFragment[] = R"GLSL(#version 300 es
precision highp float;
uniform sampler2D maskTex;
uniform ivec2 texSize;
uniform int searchRadius;
out vec4 pixel;
void main() {
    ivec2 coord = ivec2(gl_FragCoord.xy);
    float selfId = texelFetch(maskTex, coord, 0).r;
    if (selfId > 0.002) {
        pixel = vec4(0.0, selfId, 0.0, 1.0);
        return;
    }
    int best = searchRadius + 1;
    int maxX = texSize.x - 1;
    for (int dx = 1; dx <= searchRadius; ++dx) {
        float leftId = texelFetch(maskTex, ivec2(max(coord.x - dx, 0), coord.y), 0).r;
        float rightId = texelFetch(maskTex, ivec2(min(coord.x + dx, maxX), coord.y), 0).r;
        if (leftId > 0.002 || rightId > 0.002) {
            best = dx;
            break;
        }
    }
    float normDist = float(best) / float(searchRadius + 1);
    pixel = vec4(normDist, 0.0, 0.0, 1.0);
}
)GLSL";

// Separable Pass 2: exact 2D Euclidean distance to 3D entity silhouette + smooth neon outer glow.
constexpr char compositeFragment[] = R"GLSL(#version 300 es
precision highp float;
uniform sampler2D horizTex;
uniform ivec2 texSize;
uniform ivec2 viewportOrigin;
uniform int searchRadius;
uniform float lineWidth;
uniform float glowPad;
uniform float glowScale;
uniform vec4 tint;
out vec4 pixel;
void main() {
    ivec2 coord = clamp(ivec2(gl_FragCoord.xy) - viewportOrigin, ivec2(0), texSize - ivec2(1));
    vec2 center = texelFetch(horizTex, coord, 0).rg;
    float selfId = center.g;
    int maxX = texSize.x - 1;
    int maxY = texSize.y - 1;

    if (selfId > 0.002) {
        float l = texelFetch(horizTex, ivec2(max(coord.x - 1, 0), coord.y), 0).g;
        float r = texelFetch(horizTex, ivec2(min(coord.x + 1, maxX), coord.y), 0).g;
        float d = texelFetch(horizTex, ivec2(coord.x, max(coord.y - 1, 0)), 0).g;
        float u = texelFetch(horizTex, ivec2(coord.x, min(coord.y + 1, maxY)), 0).g;
        bool seam = (l > 0.002 && abs(l - selfId) > 0.002) ||
                    (r > 0.002 && abs(r - selfId) > 0.002) ||
                    (d > 0.002 && abs(d - selfId) > 0.002) ||
                    (u > 0.002 && abs(u - selfId) > 0.002);
        if (!seam) discard;
        vec3 seamRgb = mix(tint.rgb, vec3(1.0), 0.25);
        pixel = vec4(seamRgb, 0.72 * tint.a);
        return;
    }

    float scale = float(searchRadius + 1);
    float minDistSq = scale * scale;
    for (int dy = -searchRadius; dy <= searchRadius; ++dy) {
        float fy = float(dy);
        if (fy * fy >= minDistSq) continue;
        int sy = clamp(coord.y + dy, 0, maxY);
        float dx = texelFetch(horizTex, ivec2(coord.x, sy), 0).r * scale;
        if (dx >= scale - 0.5) continue;
        float distSq = dx * dx + fy * fy;
        minDistSq = min(minDistSq, distSq);
    }

    float dist = sqrt(minDistSq);
    if (dist > lineWidth + glowPad) discard;
    float core = 1.0 - smoothstep(max(lineWidth - 0.55, 0.0), lineWidth + 0.65, dist);
    float t = clamp((dist - lineWidth) / max(glowPad, 0.001), 0.0, 1.0);
    float halo = exp(-t * t * 3.8) * (1.0 - t) * 0.74 * max(glowScale, 0.0);
    float alpha = clamp(max(core, halo) * tint.a, 0.0, 1.0);
    if (alpha < 0.004) discard;
    vec3 rgb = mix(tint.rgb, mix(tint.rgb, vec3(1.0), 0.35), core);
    pixel = vec4(rgb, alpha);
}
)GLSL";

struct Unit1Guard {
    GLint previousTexture = 0;
    GLint previousSampler = 0;
    Unit1Guard() {
        glActiveTexture(GL_TEXTURE1);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
        glGetIntegerv(GL_SAMPLER_BINDING, &previousSampler);
        glActiveTexture(GL_TEXTURE0);
    }
    ~Unit1Guard() {
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));
        glBindSampler(1, static_cast<GLuint>(previousSampler));
        glActiveTexture(GL_TEXTURE0);
    }
};

std::array<float, 4> argbToRgba(uint32_t argb) {
    constexpr uint32_t byteMask = 0xff;
    constexpr uint32_t alphaShift = 24, redShift = 16, greenShift = 8;
    constexpr float scale = 1.0f / byteMask;
    const uint32_t alpha = argb >> alphaShift;
    const uint32_t red = (argb >> redShift) & byteMask;
    const uint32_t green = (argb >> greenShift) & byteMask;
    const uint32_t blue = argb & byteMask;
    return {red * scale, green * scale, blue * scale, alpha * scale};
}

} // namespace

void WorldBatch::ensureOutlineTargets(int targetWidth, int targetHeight) {
    if (!outlineSkinSampler) {
        glGenSamplers(1, &outlineSkinSampler);
        glSamplerParameteri(outlineSkinSampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glSamplerParameteri(outlineSkinSampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glSamplerParameteri(outlineSkinSampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(outlineSkinSampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    if (outlineMaskTex && outlineHorizTex && outlineWidth == targetWidth && outlineHeight == targetHeight) return;

    glDeleteTextures(1, &outlineMaskTex);
    glDeleteRenderbuffers(1, &outlineMaskDepth);
    glDeleteTextures(1, &outlineHorizTex);

    outlineWidth = targetWidth;
    outlineHeight = targetHeight;

    glGenTextures(1, &outlineMaskTex);
    glBindTexture(GL_TEXTURE_2D, outlineMaskTex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_R8, outlineWidth, outlineHeight);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenRenderbuffers(1, &outlineMaskDepth);
    glBindRenderbuffer(GL_RENDERBUFFER, outlineMaskDepth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, outlineWidth, outlineHeight);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);

    if (!outlineMaskFbo) glGenFramebuffers(1, &outlineMaskFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, outlineMaskFbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, outlineMaskTex, 0);
    glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, outlineMaskDepth);
    if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glDeleteTextures(1, &outlineMaskTex);
        outlineMaskTex = 0;
        throw Error("render_outline", "无法创建实体轮廓掩码帧缓冲");
    }

    glGenTextures(1, &outlineHorizTex);
    glBindTexture(GL_TEXTURE_2D, outlineHorizTex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RG8, outlineWidth, outlineHeight);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    if (!outlineHorizFbo) glGenFramebuffers(1, &outlineHorizFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, outlineHorizFbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, outlineHorizTex, 0);
    if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glDeleteTextures(1, &outlineHorizTex);
        outlineHorizTex = 0;
        throw Error("render_outline", "无法创建实体轮廓距离帧缓冲");
    }
}

void WorldBatch::drawModelOutline(const game::CameraSnapshot::View& camera,
                                  const std::vector<ModelTriangle>& triangles,
                                  const Viewport& viewport, uint32_t color, float lineWidth, bool depthTest,
                                  float glowIntensity) {
    if (triangles.empty()) return;
    selectContext();

    std::vector<size_t> order(triangles.size());
    for (size_t i = 0; i < triangles.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return triangles[a].skinTexture < triangles[b].skinTexture;
    });

    std::vector<ModelVertex> vertices;
    vertices.reserve(triangles.size() * 3);
    std::vector<SkinBatch> batches;
    for (size_t idx : order) {
        const ModelTriangle& tri = triangles[idx];
        const GLuint tex = static_cast<GLuint>(tri.skinTexture);
        if (batches.empty() || batches.back().texture != tex) {
            batches.push_back({tex, static_cast<GLint>(vertices.size()), 0});
        }
        const float encodedId = static_cast<float>((tri.entityId % 254U) + 1U) / 255.0f;
        vertices.push_back({tri.a[0], tri.a[1], tri.a[2], tri.uvA[0], tri.uvA[1], encodedId});
        vertices.push_back({tri.b[0], tri.b[1], tri.b[2], tri.uvB[0], tri.uvB[1], encodedId});
        vertices.push_back({tri.c[0], tri.c[1], tri.c[2], tri.uvC[0], tri.uvC[1], encodedId});
        batches.back().vertexCount += 3;
    }

    const Pass pass;
    const Unit1Guard unit1Guard;
    GLfloat savedClearColor[4]{};
    GLfloat savedClearDepth = 1.0f;
    glGetFloatv(GL_COLOR_CLEAR_VALUE, savedClearColor);
    glGetFloatv(GL_DEPTH_CLEAR_VALUE, &savedClearDepth);

    if (depthTest) copyDepth(viewport, static_cast<unsigned>(pass.draw));
    ensureOutlineTargets(viewport[2], viewport[3]);
    if (!outlineMaskProgram) outlineMaskProgram = linkProgram(maskVertex, maskFragment);
    if (!outlineHorizProgram) outlineHorizProgram = linkProgram(fullscreenVertex, horizFragment);
    if (!outlineCompositeProgram) outlineCompositeProgram = linkProgram(fullscreenVertex, compositeFragment);
    if (!outlineFullArray) glGenVertexArrays(1, &outlineFullArray);
    if (!outlineMaskArray) {
        glGenVertexArrays(1, &outlineMaskArray);
        glBindVertexArray(outlineMaskArray);
        glGenBuffers(1, &outlineMaskBuffer);
        glBindBuffer(GL_ARRAY_BUFFER, outlineMaskBuffer);
        constexpr GLsizei stride = sizeof(ModelVertex);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, nullptr);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(ModelVertex, u)));
        glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(ModelVertex, id)));
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glEnableVertexAttribArray(2);
    }

    // Pass 1: rasterize entity 3D models with live skin alpha cutout into mask FBO.
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, outlineMaskFbo);
    glViewport(0, 0, outlineWidth, outlineHeight);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_BLEND);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClearDepthf(1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glClearColor(savedClearColor[0], savedClearColor[1], savedClearColor[2], savedClearColor[3]);
    glClearDepthf(savedClearDepth);

    glBindVertexArray(outlineMaskArray);
    glBindBuffer(GL_ARRAY_BUFFER, outlineMaskBuffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(sizeof(ModelVertex) * vertices.size()),
                 vertices.data(), GL_STREAM_DRAW);
    glUseProgram(outlineMaskProgram);
    glUniformMatrix4fv(glGetUniformLocation(outlineMaskProgram, "transform"), 1, GL_FALSE, camera.matrix.data());
    glUniform1i(glGetUniformLocation(outlineMaskProgram, "useDepth"), depthTest ? 1 : 0);
    glUniform1f(glGetUniformLocation(outlineMaskProgram, "depthBias"), 0.0003f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, depthTest ? depthTexture : 0);
    glBindSampler(0, 0);
    glUniform1i(glGetUniformLocation(outlineMaskProgram, "sceneDepth"), 0);
    glUniform1i(glGetUniformLocation(outlineMaskProgram, "skinTex"), 1);
    const GLint useSkinLoc = glGetUniformLocation(outlineMaskProgram, "useSkin");

    glActiveTexture(GL_TEXTURE1);
    glBindSampler(1, outlineSkinSampler);
    for (const SkinBatch& batch : batches) {
        const bool hasSkin = batch.texture != 0 && glIsTexture(batch.texture) == GL_TRUE;
        glUniform1i(useSkinLoc, hasSkin ? 1 : 0);
        glBindTexture(GL_TEXTURE_2D, hasSkin ? batch.texture : 0);
        glDrawArrays(GL_TRIANGLES, batch.firstVertex, batch.vertexCount);
    }
    glActiveTexture(GL_TEXTURE0);

    compositeOutlineFromMask(viewport, static_cast<unsigned>(pass.draw), color, lineWidth, glowIntensity);
}

void WorldBatch::compositeOutlineFromMask(const Viewport& viewport, unsigned targetFbo, uint32_t color,
                                          float lineWidth, float glowIntensity) {
    if (!outlineHorizProgram) outlineHorizProgram = linkProgram(fullscreenVertex, horizFragment);
    if (!outlineCompositeProgram) outlineCompositeProgram = linkProgram(fullscreenVertex, compositeFragment);
    if (!outlineFullArray) glGenVertexArrays(1, &outlineFullArray);

    // Separable Pass 2: horizontal 1D distance transform into outlineHorizFbo.
    const float padScale = std::clamp(glowIntensity, 0.25f, 2.0f);
    const float glowPad = std::max(4.0f, lineWidth * 1.8f + 2.5f) * padScale;
    const int searchRadius = std::clamp(static_cast<int>(std::ceil(lineWidth + glowPad)), 5, 22);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, outlineHorizFbo);
    glViewport(0, 0, outlineWidth, outlineHeight);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glUseProgram(outlineHorizProgram);
    glUniform2i(glGetUniformLocation(outlineHorizProgram, "texSize"), outlineWidth, outlineHeight);
    glUniform1i(glGetUniformLocation(outlineHorizProgram, "searchRadius"), searchRadius);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, outlineMaskTex);
    glBindSampler(0, 0);
    glUniform1i(glGetUniformLocation(outlineHorizProgram, "maskTex"), 0);
    glBindVertexArray(outlineFullArray);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    // Separable Pass 3: vertical exact Euclidean distance + neon outer glow composite onto scene.
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, targetFbo);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(outlineCompositeProgram);
    glUniform2i(glGetUniformLocation(outlineCompositeProgram, "texSize"), outlineWidth, outlineHeight);
    glUniform2i(glGetUniformLocation(outlineCompositeProgram, "viewportOrigin"), viewport[0], viewport[1]);
    glUniform1i(glGetUniformLocation(outlineCompositeProgram, "searchRadius"), searchRadius);
    glUniform1f(glGetUniformLocation(outlineCompositeProgram, "lineWidth"), lineWidth);
    glUniform1f(glGetUniformLocation(outlineCompositeProgram, "glowPad"), glowPad);
    glUniform1f(glGetUniformLocation(outlineCompositeProgram, "glowScale"), glowIntensity);
    const std::array<float, 4> rgba = argbToRgba(color);
    glUniform4f(glGetUniformLocation(outlineCompositeProgram, "tint"), rgba[0], rgba[1], rgba[2], rgba[3]);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, outlineHorizTex);
    glBindSampler(0, 0);
    glUniform1i(glGetUniformLocation(outlineCompositeProgram, "horizTex"), 0);
    glBindVertexArray(outlineFullArray);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

}
