#include "WorldBatch.h"
#include "Pass.h"
#include "ShaderProgram.h"
#include <cassert>
#include <GLES3/gl3.h>

namespace infinite::render {
namespace {

constexpr char fullscreenVertex[] = R"GLSL(#version 300 es
precision highp float;
out vec2 uv;
void main() {
    const vec2 corners[3] = vec2[3](vec2(-1,-1), vec2(3,-1), vec2(-1,3));
    vec2 point = corners[gl_VertexID];
    gl_Position = vec4(point, 0.0, 1.0);
    uv = point * 0.5 + 0.5;
}
)GLSL";

constexpr char blurFragment[] = R"GLSL(#version 300 es
precision highp float;
uniform sampler2D scene;
uniform vec2 direction;
uniform vec2 texel;
uniform float radius;
in vec2 uv;
out vec4 pixel;
void main() {
    vec2 stepSize = direction * texel * radius;
    vec4 color = texture(scene, uv) * 0.2;
    color += texture(scene, uv + stepSize * 0.5) * 0.2;
    color += texture(scene, uv - stepSize * 0.5) * 0.2;
    color += texture(scene, uv + stepSize) * 0.2;
    color += texture(scene, uv - stepSize) * 0.2;
    pixel = color;
}
)GLSL";

}

void WorldBatch::capturePostprocess(const Viewport& bounds, unsigned source) {
    if (!blurTexture || blurWidth != bounds[2] || blurHeight != bounds[3]) {
        glDeleteTextures(1, &blurTexture);
        glDeleteFramebuffers(1, &blurTarget);
        glActiveTexture(GL_TEXTURE0);
        glGenTextures(1, &blurTexture);
        glBindTexture(GL_TEXTURE_2D, blurTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, bounds[2], bounds[3], 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &blurTarget);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, blurTarget);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, blurTexture, 0);
        const GLenum attachment = GL_COLOR_ATTACHMENT0;
        glDrawBuffers(1, &attachment);
        if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            throw Error("render_postprocess", "无法创建场景颜色副本");
        blurWidth = bounds[2];
        blurHeight = bounds[3];
    } else {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, blurTexture);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, blurTarget);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, source);
    glBlitFramebuffer(bounds[0], bounds[1], bounds[0] + bounds[2], bounds[1] + bounds[3],
        0, 0, blurWidth, blurHeight, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, source);
    glBindSampler(0, 0);
}

void WorldBatch::drawCameraMotionBlur(const Viewport& viewport, float directionX, float directionY,
                                      float radiusPixels) {
    assert(radiusPixels > 0);
    selectContext();
    const Pass pass;
    if (!blurProgram) blurProgram = linkProgram(fullscreenVertex, blurFragment);
    if (!blurArray) glGenVertexArrays(1, &blurArray);
    capturePostprocess(viewport, static_cast<unsigned>(pass.draw));
    glUseProgram(blurProgram);
    glUniform1i(glGetUniformLocation(blurProgram, "scene"), 0);
    glUniform2f(glGetUniformLocation(blurProgram, "direction"), directionX, directionY);
    glUniform2f(glGetUniformLocation(blurProgram, "texel"), 1.0f / blurWidth, 1.0f / blurHeight);
    glUniform1f(glGetUniformLocation(blurProgram, "radius"), radiusPixels);
    glBindVertexArray(blurArray);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

}
