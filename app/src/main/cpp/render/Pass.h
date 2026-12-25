#pragma once

#include <GLES3/gl3.h>
#include <array>

namespace infinite::render {

// Capture only the bindings and switches used by the shared world overlay pass.
class Pass {
    static constexpr GLenum caps[] = {GL_BLEND, GL_CULL_FACE, GL_SCISSOR_TEST, GL_STENCIL_TEST,
        GL_DEPTH_TEST, GL_RASTERIZER_DISCARD, GL_SAMPLE_ALPHA_TO_COVERAGE, GL_SAMPLE_COVERAGE,
        GL_POLYGON_OFFSET_FILL};
    std::array<GLboolean, std::size(caps)> enabled{};
    GLint program, array, buffer, read, active, texture, sampler;
    GLint srcColor, dstColor, srcAlpha, dstAlpha, eqColor, eqAlpha, depthFunc;
    GLboolean depthMask, colorMask[4];

public:
    GLint draw;
    Pass() {
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &array);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &buffer);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
        glGetIntegerv(GL_SAMPLER_BINDING, &sampler);
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &eqColor);
        glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &eqAlpha);
        glGetIntegerv(GL_BLEND_SRC_RGB, &srcColor);
        glGetIntegerv(GL_BLEND_DST_RGB, &dstColor);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &srcAlpha);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &dstAlpha);
        glGetIntegerv(GL_DEPTH_FUNC, &depthFunc);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
        glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
        for (size_t i = 0; i < enabled.size(); ++i) {
            enabled[i] = glIsEnabled(caps[i]);
            glDisable(caps[i]);
        }
        glDepthMask(GL_FALSE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glEnable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    }
    ~Pass() {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, read);
        glUseProgram(program);
        glBindVertexArray(array);
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        glBindTexture(GL_TEXTURE_2D, texture);
        glBindSampler(0, sampler);
        glActiveTexture(active);
        glBlendEquationSeparate(eqColor, eqAlpha);
        glBlendFuncSeparate(srcColor, dstColor, srcAlpha, dstAlpha);
        glDepthFunc(depthFunc);
        glDepthMask(depthMask);
        glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
        for (size_t i = 0; i < enabled.size(); ++i) {
            if (enabled[i]) glEnable(caps[i]);
            else glDisable(caps[i]);
        }
    }
};

}
