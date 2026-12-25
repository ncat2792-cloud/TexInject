#include "WorldBatch.h"
#include "Pass.h"
#include "ShaderProgram.h"
#include <GLES3/gl3.h>
#include <array>

namespace infinite::render {
namespace {

constexpr char glowVertex[] = R"GLSL(#version 300 es
precision highp float;
layout(location=0) in vec3 first;
layout(location=1) in vec3 second;
layout(location=2) in vec3 third;
layout(location=3) in vec4 tint;
layout(location=4) in float width;
layout(location=5) in int triangle;
uniform mat4 transform;
uniform vec2 targetSize;
uniform float glowIntensity;
out vec2 localPos;
out float halfLen;
out float coreHalf;
out float glowPad;
out vec4 outColor;
out float fragDepthNdc;

bool intersectPlane(float a, float b, inout vec2 interval) {
    if (a < 0.0 && b < 0.0) return false;
    if (a < 0.0) interval.x = max(interval.x, a / (a - b));
    if (b < 0.0) interval.y = min(interval.y, a / (a - b));
    return interval.x < interval.y;
}

void main() {
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    localPos = vec2(0.0);
    halfLen = 0.0;
    coreHalf = 1.0;
    glowPad = 4.0;
    outColor = tint;
    fragDepthNdc = 1.0;
    if (triangle != 0) return;

    const float eyePlane = 0.04;
    const float minProjectedLength = 0.01;
    vec4 a = transform * vec4(first, 1.0);
    vec4 b = transform * vec4(second, 1.0);
    vec2 interval = vec2(0.0, 1.0);
    if (!intersectPlane(a.w - eyePlane, b.w - eyePlane, interval)) return;
    for (int axis = 0; axis < 3; ++axis) {
        if (!intersectPlane(a.w + a[axis], b.w + b[axis], interval)) return;
        if (!intersectPlane(a.w - a[axis], b.w - b[axis], interval)) return;
    }

    vec4 start = mix(a, b, interval.x);
    vec4 end = mix(a, b, interval.y);
    vec2 pA = (start.xy / start.w * 0.5 + 0.5) * targetSize;
    vec2 pB = (end.xy / end.w * 0.5 + 0.5) * targetSize;
    vec2 delta = pB - pA;
    float segLen = length(delta);
    if (segLen < minProjectedLength) return;

    vec2 dir = delta / segLen;
    vec2 perp = vec2(-dir.y, dir.x);
    coreHalf = max(0.7, width * 0.55);
    float padScale = clamp(glowIntensity, 0.25, 2.0);
    glowPad = max(4.5, width * 2.4 + 3.0) * padScale;
    float extent = coreHalf + glowPad;

    float endSign = gl_VertexID < 2 ? -1.0 : 1.0;
    float sideSign = (gl_VertexID % 2 == 0) ? 1.0 : -1.0;
    vec2 base = gl_VertexID < 2 ? pA : pB;
    vec2 pixelPos = base + dir * (endSign * extent) + perp * (sideSign * extent);
    vec2 ndc = (pixelPos / targetSize) * 2.0 - 1.0;
    vec4 clipRef = gl_VertexID < 2 ? start : end;
    fragDepthNdc = clipRef.z / clipRef.w;

    halfLen = segLen * 0.5;
    localPos = vec2(endSign * (halfLen + extent), sideSign * extent);
    gl_Position = vec4(ndc, fragDepthNdc, 1.0);
}
)GLSL";

constexpr char glowFragment[] = R"GLSL(#version 300 es
precision highp float;
uniform highp sampler2D sceneDepth;
uniform vec2 depthRange;
uniform int useDepth;
uniform float glowIntensity;
in vec2 localPos;
in float halfLen;
in float coreHalf;
in float glowPad;
in vec4 outColor;
in float fragDepthNdc;
out vec4 pixel;

void main() {
    if (useDepth != 0) {
        float sceneZ = texelFetch(sceneDepth, ivec2(gl_FragCoord.xy), 0).r;
        float segZ = mix(depthRange.x, depthRange.y, fragDepthNdc * 0.5 + 0.5);
        if (segZ > sceneZ + 0.0008) discard;
    }
    vec2 q = vec2(max(abs(localPos.x) - halfLen, 0.0), localPos.y);
    float dist = length(q);
    float core = 1.0 - smoothstep(max(coreHalf - 0.55, 0.0), coreHalf + 0.65, dist);
    float t = clamp((dist - coreHalf) / glowPad, 0.0, 1.0);
    float halo = exp(-t * t * 4.2) * (1.0 - t) * 0.68 * max(glowIntensity, 0.0);
    float alpha = clamp(max(core, halo) * outColor.a, 0.0, 1.0);
    if (alpha < 0.004) discard;
    vec3 rgb = mix(outColor.rgb, mix(outColor.rgb, vec3(1.0), 0.36), core);
    pixel = vec4(rgb * alpha, alpha);
}
)GLSL";

constexpr char glowCompositeVertex[] = R"GLSL(#version 300 es
precision highp float;
out vec2 uv;
void main() {
    const vec2 corners[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));
    vec2 point = corners[gl_VertexID];
    gl_Position = vec4(point, 0.0, 1.0);
    uv = point * 0.5 + 0.5;
}
)GLSL";

constexpr char glowCompositeFragment[] = R"GLSL(#version 300 es
precision highp float;
uniform sampler2D glowMap;
in vec2 uv;
out vec4 pixel;
void main() {
    vec4 sampleColor = texture(glowMap, uv);
    if (sampleColor.a < 0.004) discard;
    pixel = sampleColor;
}
)GLSL";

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

void WorldBatch::ensureGlowTarget(int targetWidth, int targetHeight) {
    if (glowTexture && glowWidth == targetWidth && glowHeight == targetHeight) return;
    glDeleteTextures(1, &glowTexture);
    glGenTextures(1, &glowTexture);
    glBindTexture(GL_TEXTURE_2D, glowTexture);
    glowWidth = targetWidth;
    glowHeight = targetHeight;
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, glowWidth, glowHeight);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (!glowTarget) glGenFramebuffers(1, &glowTarget);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, glowTarget);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, glowTexture, 0);
    if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glDeleteTextures(1, &glowTexture);
        glowTexture = 0;
        throw Error("render_glow", "无法创建外发光离屏帧缓冲");
    }
}

void WorldBatch::drawGlowGeometry(const game::CameraSnapshot::View& camera, const std::vector<Primitive>& primitives,
                                  const Viewport& viewport, bool depthTest, float glowIntensity) {
    if (primitives.empty()) return;
    selectContext();
    instances.clear();
    instances.reserve(primitives.size());
    for (const Primitive& primitive : primitives) {
        const auto relative = [&](size_t start) -> std::array<float, 3> {
            return {static_cast<float>(primitive.points[start] - camera.eye[0]),
                    static_cast<float>(primitive.points[start + 1] - camera.eye[1]),
                    static_cast<float>(primitive.points[start + 2] - camera.eye[2])};
        };
        instances.push_back({relative(0), relative(3), relative(6), argbToRgba(primitive.color),
                             primitive.width, primitive.triangle});
    }

    const Pass pass;
    GLfloat savedClear[4]{};
    GLfloat depthRange[2]{0.0f, 1.0f};
    glGetFloatv(GL_COLOR_CLEAR_VALUE, savedClear);
    glGetFloatv(GL_DEPTH_RANGE, depthRange);

    if (depthTest) copyDepth(viewport, pass.draw);
    ensureGlowTarget(viewport[2], viewport[3]);
    if (!glowProgram) glowProgram = linkProgram(glowVertex, glowFragment);
    if (!glowCompositeProgram) glowCompositeProgram = linkProgram(glowCompositeVertex, glowCompositeFragment);
    if (!glowArray) glGenVertexArrays(1, &glowArray);
    if (!scriptStream.array) initializeStream(scriptStream);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, glowTarget);
    glViewport(0, 0, glowWidth, glowHeight);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glClearColor(savedClear[0], savedClear[1], savedClear[2], savedClear[3]);

    glBindVertexArray(scriptStream.array);
    glBindBuffer(GL_ARRAY_BUFFER, scriptStream.buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(Instance) * instances.size(), instances.data(), GL_STREAM_DRAW);

    glUseProgram(glowProgram);
    glUniformMatrix4fv(glGetUniformLocation(glowProgram, "transform"), 1, GL_FALSE, camera.matrix.data());
    glUniform2f(glGetUniformLocation(glowProgram, "targetSize"), float(glowWidth), float(glowHeight));
    glUniform2f(glGetUniformLocation(glowProgram, "depthRange"), depthRange[0], depthRange[1]);
    glUniform1i(glGetUniformLocation(glowProgram, "useDepth"), depthTest ? 1 : 0);
    glUniform1f(glGetUniformLocation(glowProgram, "glowIntensity"), glowIntensity);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, depthTest ? depthTexture : 0);
    glBindSampler(0, 0);
    glUniform1i(glGetUniformLocation(glowProgram, "sceneDepth"), 0);

    // GL_MAX accumulation eliminates overlap hotspots and seams at shared corners.
    glDisable(GL_DEPTH_TEST);
    glBlendEquationSeparate(GL_MAX, GL_MAX);
    glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ONE, GL_ONE);
    constexpr GLsizei corners = 4;
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, corners, static_cast<GLsizei>(instances.size()));

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, pass.draw);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glUseProgram(glowCompositeProgram);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, glowTexture);
    glBindSampler(0, 0);
    glUniform1i(glGetUniformLocation(glowCompositeProgram, "glowMap"), 0);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glBindVertexArray(glowArray);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

}
