#include "WorldBatch.h"
#include "Pass.h"
#include "ShaderProgram.h"
#include <GLES3/gl3.h>
#include <array>

namespace infinite::render {
namespace {

constexpr char toolFullscreenVertex[] = R"GLSL(#version 300 es
precision highp float;
void main() {
    const vec2 corners[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));
    gl_Position = vec4(corners[gl_VertexID], 0.0, 1.0);
}
)GLSL";

// Extract exact first-person held-tool pixel silhouette by comparing pre-hand and post-hand color/depth.
constexpr char toolMaskFragment[] = R"GLSL(#version 300 es
precision highp float;
uniform sampler2D beforeColor;
uniform sampler2D afterColor;
uniform highp sampler2D beforeDepth;
uniform highp sampler2D afterDepth;
out vec4 pixel;
void main() {
    ivec2 coord = ivec2(gl_FragCoord.xy);
    vec3 c0 = texelFetch(beforeColor, coord, 0).rgb;
    vec3 c1 = texelFetch(afterColor, coord, 0).rgb;
    float d0 = texelFetch(beforeDepth, coord, 0).r;
    float d1 = texelFetch(afterDepth, coord, 0).r;
    bool depthCloser = (d1 + 0.000015 < d0);
    bool colorDiff = length(c1 - c0) > 0.014;
    pixel = vec4((depthCloser || colorDiff) ? (1.0 / 255.0) : 0.0, 0.0, 0.0, 1.0);
}
)GLSL";

class ExtraUnitsGuard {
    std::array<GLint, 3> textures{};
    std::array<GLint, 3> samplers{};
    std::array<GLint, 4> savedViewport{};

public:
    ExtraUnitsGuard() {
        glGetIntegerv(GL_VIEWPORT, savedViewport.data());
        for (size_t i = 0; i < textures.size(); ++i) {
            glActiveTexture(GL_TEXTURE1 + static_cast<GLenum>(i));
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &textures[i]);
            glGetIntegerv(GL_SAMPLER_BINDING, &samplers[i]);
        }
        glActiveTexture(GL_TEXTURE0);
    }
    ~ExtraUnitsGuard() {
        for (size_t i = 0; i < textures.size(); ++i) {
            glActiveTexture(GL_TEXTURE1 + static_cast<GLenum>(i));
            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(textures[i]));
            glBindSampler(static_cast<GLuint>(i + 1), static_cast<GLuint>(samplers[i]));
        }
        glActiveTexture(GL_TEXTURE0);
        glViewport(savedViewport[0], savedViewport[1], savedViewport[2], savedViewport[3]);
    }
};

} // namespace

void WorldBatch::ensureToolTargets(int targetWidth, int targetHeight, unsigned depthInternalFormat) {
    if (toolBeforeColorTex && toolBeforeDepthTex && toolWidth == targetWidth &&
        toolHeight == targetHeight && toolDepthFormat == depthInternalFormat) {
        return;
    }

    glDeleteTextures(1, &toolBeforeColorTex);
    glDeleteTextures(1, &toolBeforeDepthTex);
    toolWidth = targetWidth;
    toolHeight = targetHeight;
    toolDepthFormat = depthInternalFormat;

    glActiveTexture(GL_TEXTURE0);
    glGenTextures(1, &toolBeforeColorTex);
    glBindTexture(GL_TEXTURE_2D, toolBeforeColorTex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, toolWidth, toolHeight);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    if (!toolBeforeColorFbo) glGenFramebuffers(1, &toolBeforeColorFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, toolBeforeColorFbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, toolBeforeColorTex, 0);
    if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glDeleteTextures(1, &toolBeforeColorTex);
        toolBeforeColorTex = 0;
        throw Error("render_tool_outline", "无法创建工具描边颜色缓存");
    }

    glGenTextures(1, &toolBeforeDepthTex);
    glBindTexture(GL_TEXTURE_2D, toolBeforeDepthTex);
    glTexStorage2D(GL_TEXTURE_2D, 1, toolDepthFormat, toolWidth, toolHeight);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    if (!toolBeforeDepthFbo) glGenFramebuffers(1, &toolBeforeDepthFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, toolBeforeDepthFbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, toolBeforeDepthTex, 0);
    if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glDeleteTextures(1, &toolBeforeDepthTex);
        toolBeforeDepthTex = 0;
        throw Error("render_tool_outline", "无法创建工具描边深度缓存");
    }
}

bool WorldBatch::beginToolCapture(const Viewport& viewport) {
    if (!overlayTargetReady()) return false;
    selectContext();
    const Pass pass;
    const unsigned depthInternal = queryDepthFormat(static_cast<unsigned>(pass.draw));
    ensureToolTargets(viewport[2], viewport[3], depthInternal);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, pass.draw);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, toolBeforeColorFbo);
    glBlitFramebuffer(viewport[0], viewport[1], viewport[0] + toolWidth, viewport[1] + toolHeight,
                      0, 0, toolWidth, toolHeight, GL_COLOR_BUFFER_BIT, GL_NEAREST);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, toolBeforeDepthFbo);
    glBlitFramebuffer(viewport[0], viewport[1], viewport[0] + toolWidth, viewport[1] + toolHeight,
                      0, 0, toolWidth, toolHeight, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    return true;
}

void WorldBatch::endToolOutline(const Viewport& viewport, uint32_t color, float lineWidth, float glowIntensity) {
    if (!toolBeforeColorTex || !toolBeforeDepthTex || toolWidth != viewport[2] || toolHeight != viewport[3]) return;
    if (!overlayTargetReady()) return;
    selectContext();
    const Pass pass;
    const ExtraUnitsGuard extraGuard;

    capturePostprocess(viewport, static_cast<unsigned>(pass.draw));
    copyDepth(viewport, static_cast<unsigned>(pass.draw));
    ensureOutlineTargets(viewport[2], viewport[3]);
    if (!toolMaskProgram) toolMaskProgram = linkProgram(toolFullscreenVertex, toolMaskFragment);
    if (!outlineFullArray) glGenVertexArrays(1, &outlineFullArray);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, outlineMaskFbo);
    glViewport(0, 0, outlineWidth, outlineHeight);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glUseProgram(toolMaskProgram);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, toolBeforeColorTex);
    glBindSampler(0, 0);
    glUniform1i(glGetUniformLocation(toolMaskProgram, "beforeColor"), 0);

    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, blurTexture);
    glBindSampler(1, 0);
    glUniform1i(glGetUniformLocation(toolMaskProgram, "afterColor"), 1);

    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, toolBeforeDepthTex);
    glBindSampler(2, 0);
    glUniform1i(glGetUniformLocation(toolMaskProgram, "beforeDepth"), 2);

    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, depthTexture);
    glBindSampler(3, 0);
    glUniform1i(glGetUniformLocation(toolMaskProgram, "afterDepth"), 3);

    glBindVertexArray(outlineFullArray);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    compositeOutlineFromMask(viewport, static_cast<unsigned>(pass.draw), color, lineWidth, glowIntensity);
}

}
