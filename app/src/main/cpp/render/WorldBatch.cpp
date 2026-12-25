#include "WorldBatch.h"
#include "Pass.h"
#include "ShaderProgram.h"
#include <EGL/egl.h>
#include <cassert>
#include <cstddef>

namespace infinite::render {
namespace {

constexpr char geometryVertex[] = R"GLSL(#version 300 es
precision highp float;
layout(location=0) in vec3 first;
layout(location=1) in vec3 second;
layout(location=2) in vec3 third;
layout(location=3) in vec4 tint;
layout(location=4) in float width;
layout(location=5) in int triangle;
uniform mat4 transform;
uniform vec3 origin;
uniform vec4 viewport;
uniform float depthBias;
out vec4 color;

bool intersectPlane(float a, float b, inout vec2 interval) {
    if (a < 0.0 && b < 0.0) return false;
    if (a < 0.0) interval.x = max(interval.x, a / (a - b));
    if (b < 0.0) interval.y = min(interval.y, a / (a - b));
    return interval.x < interval.y;
}

void main() {
    color = tint;
    if (triangle != 0) {
        // The repeated third corner makes the strip's second triangle degenerate.
        vec3 vertex = third;
        if (gl_VertexID == 0) vertex = first;
        if (gl_VertexID == 1) vertex = second;
        gl_Position = transform * vec4(vertex + origin, 1.0);
        return;
    }
    const float eyePlane = 0.04;
    const float minProjectedLength = 0.01;
    vec4 a = transform * vec4(first + origin, 1.0);
    vec4 b = transform * vec4(second + origin, 1.0);
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    vec2 interval = vec2(0.0, 1.0);
    if (!intersectPlane(a.w - eyePlane, b.w - eyePlane, interval)) return;
    for (int axis = 0; axis < 3; ++axis) {
        if (!intersectPlane(a.w + a[axis], b.w + b[axis], interval)) return;
        if (!intersectPlane(a.w - a[axis], b.w - b[axis], interval)) return;
    }
    vec4 start = mix(a, b, interval.x);
    vec4 end = mix(a, b, interval.y);
    vec2 direction = (end.xy / end.w - start.xy / start.w) * viewport.zw;
    if (length(direction) < minProjectedLength) return;
    vec2 normal = normalize(vec2(-direction.y, direction.x));
    float side = gl_VertexID % 2 == 0 ? 1.0 : -1.0;
    vec4 corner = gl_VertexID < 2 ? start : end;
    corner.xy += normal * side * width * corner.w / viewport.zw;
    corner.z -= depthBias * corner.w;
    gl_Position = corner;
}
)GLSL";
constexpr char geometryFragment[] = R"GLSL(#version 300 es
precision highp float;
in vec4 color;
out vec4 pixel;
void main() { pixel = color; }
)GLSL";
constexpr char surfaceVertex[] = R"GLSL(#version 300 es
precision highp float;
uniform mat4 transform;
flat out mat4 unproject;
void main() {
    const vec2 corners[3] = vec2[3](vec2(-1,-1), vec2(3,-1), vec2(-1,3));
    gl_Position = vec4(corners[gl_VertexID], 0.0, 1.0);
    unproject = inverse(transform);
}
)GLSL";
constexpr char surfaceFragment[] = R"GLSL(#version 300 es
precision highp float;
uniform highp sampler2D scene;
uniform vec3 depth;
uniform vec4 viewport;
uniform vec3 origin;
flat in mat4 unproject;
out vec4 pixel;
void main() {
    vec2 local = gl_FragCoord.xy - viewport.xy;
    float z = texelFetch(scene, ivec2(local), 0).r;
    vec3 screen = vec3(local / viewport.zw, (z - depth.x) / (depth.y - depth.x));
    vec4 relative = unproject * vec4(2.0 * screen - 1.0, 1.0);
    vec3 point = relative.xyz / relative.w - origin;
    vec3 normal = cross(dFdx(point), dFdy(point));
    vec2 stepSize = clamp(fwidth(point.xz), 0.004, 0.16);
    if (z == depth.z || abs(relative.w) < 0.000001 || abs(normal.y) < 0.55 * length(normal)) discard;
    if (any(lessThan(point, vec3(-32))) || any(greaterThan(point, vec3(48)))) discard;
    vec2 delta = abs(point.xz - 16.0 * round(point.xz / 16.0));
    vec2 coverage = 1.0 - smoothstep(0.65 * stepSize, 1.65 * stepSize, delta);
    float weight = max(coverage.x, coverage.y);
    if (weight == 0.0) discard;
    vec2 center = abs(point.xz - 8.0);
    bool current = (abs(center.x - 8.0) < 1.7 * stepSize.x && center.y <= 8.0) ||
                   (abs(center.y - 8.0) < 1.7 * stepSize.y && center.x <= 8.0);
    vec3 tint = current ? vec3(1.0, 0.83, 0.18) : vec3(0.18, 0.78, 1.0);
    pixel = vec4(tint, weight * 0.93);
}
)GLSL";

GLenum depthFormatImpl(GLuint source) {
    if (source) {
        GLint type;
        glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type);
        if (type == GL_RENDERBUFFER) {
            GLint name, previous, internal;
            glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &name);
            glGetIntegerv(GL_RENDERBUFFER_BINDING, &previous);
            glBindRenderbuffer(GL_RENDERBUFFER, name);
            glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_INTERNAL_FORMAT, &internal);
            glBindRenderbuffer(GL_RENDERBUFFER, previous);
            return internal;
        }
    }
    GLint bits, stencil;
    glGetIntegerv(GL_DEPTH_BITS, &bits);
    glGetIntegerv(GL_STENCIL_BITS, &stencil);
    if (bits == 16) return GL_DEPTH_COMPONENT16;
    if (bits == 24) return stencil ? GL_DEPTH24_STENCIL8 : GL_DEPTH_COMPONENT24;
    if (bits == 32) return stencil ? GL_DEPTH32F_STENCIL8 : GL_DEPTH_COMPONENT32F;
    throw Error("render_depth", "当前世界帧缺少深度附件");
}
std::array<float, 4> rgba(uint32_t argb) {
    constexpr uint32_t byteMask = 0xff;
    constexpr uint32_t alphaShift = 24, redShift = 16, greenShift = 8;
    constexpr float scale = 1.0f / byteMask;
    const uint32_t alpha = argb >> alphaShift;
    const uint32_t red = (argb >> redShift) & byteMask;
    const uint32_t green = (argb >> greenShift) & byteMask;
    const uint32_t blue = argb & byteMask;
    return {red * scale, green * scale, blue * scale, alpha * scale};
}

enum class OverlayTargetError : uint8_t { Ok, MissingColor, MultiColor, MissingDepth };

OverlayTargetError probeOverlayTarget() {
    GLint target = GL_NONE, outputs = 0, depth = 0;
    glGetIntegerv(GL_DRAW_BUFFER0, &target);
    if (target != GL_BACK && target != GL_COLOR_ATTACHMENT0) return OverlayTargetError::MissingColor;
    glGetIntegerv(GL_MAX_DRAW_BUFFERS, &outputs);
    for (GLint slot = 1; slot < outputs; ++slot) {
        glGetIntegerv(GL_DRAW_BUFFER0 + slot, &target);
        if (target != GL_NONE) return OverlayTargetError::MultiColor;
    }
    glGetIntegerv(GL_DEPTH_BITS, &depth);
    return depth > 0 ? OverlayTargetError::Ok : OverlayTargetError::MissingDepth;
}

void bindCommonUniforms(GLuint program, int transformLoc, int viewportLoc, int originLoc,
                        const game::CameraSnapshot::View& camera, const WorldBatch::Viewport& viewport,
                        const std::array<float, 3>& origin) {
    glUseProgram(program);
    glUniformMatrix4fv(transformLoc, 1, GL_FALSE, camera.matrix.data());
    glUniform4f(viewportLoc, viewport[0], viewport[1], viewport[2], viewport[3]);
    glUniform3fv(originLoc, 1, origin.data());
}
}

void WorldBatch::selectContext() {
    const EGLContext current = eglGetCurrentContext();
    assert(current != EGL_NO_CONTEXT);
    if (context != current) {
        *this = WorldBatch{};
        context = current;
    }
    // The overlay has a single color output and reads the world's depth attachment.
    switch (probeOverlayTarget()) {
    case OverlayTargetError::Ok: return;
    case OverlayTargetError::MissingColor: throw Error("render_target", "世界帧缺少主颜色附件");
    case OverlayTargetError::MultiColor: throw Error("render_target", "世界绘制需要单个颜色附件");
    case OverlayTargetError::MissingDepth: throw Error("render_depth", "当前世界帧缺少深度附件");
    }
}

void WorldBatch::initializeStream(Stream& stream) {
    glGenVertexArrays(1, &stream.array);
    glBindVertexArray(stream.array);
    glGenBuffers(1, &stream.buffer);
    glBindBuffer(GL_ARRAY_BUFFER, stream.buffer);
    constexpr GLsizei stride = sizeof(Instance);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, nullptr);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(Instance, second)));
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(Instance, third)));
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(Instance, color)));
    glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(Instance, width)));
    glVertexAttribIPointer(5, 1, GL_INT, stride, reinterpret_cast<const void*>(offsetof(Instance, triangle)));
    constexpr GLuint attributes = 6;
    for (GLuint index = 0; index < attributes; ++index) {
        glVertexAttribDivisor(index, 1);
        glEnableVertexAttribArray(index);
    }
}

void WorldBatch::initializeGrid() {
    struct Stroke { std::array<float, 4> color; float width; };
    constexpr Stroke styles[] = {
        {{0.20f, 0.78f, 1.0f, 0.24f}, 0.9f},
        {{0.20f, 0.78f, 1.0f, 0.65f}, 1.8f},
        {{1.0f, 0.82f, 0.18f, 0.95f}, 2.8f}
    };
    initializeStream(gridStream);
    instances.clear();
    instances.reserve(ChunkGrid::count);
    for (const ChunkGrid::Segment& segment : ChunkGrid::segments()) {
        const Stroke& stroke = styles[static_cast<size_t>(segment.style)];
        const ChunkGrid::Point& a = segment.from;
        const ChunkGrid::Point& b = segment.to;
        instances.push_back({{float(a.x), float(a.y), float(a.z)}, {float(b.x), float(b.y), float(b.z)},
                             {}, stroke.color, stroke.width, 0});
    }
    glBufferData(GL_ARRAY_BUFFER, sizeof(Instance) * instances.size(), instances.data(), GL_STATIC_DRAW);
}

void WorldBatch::drawInstances(const game::CameraSnapshot::View& camera, const Viewport& viewport,
                               const std::array<float, 3>& origin, float depthBias, size_t count, bool depthTest) {
    if (!geometryProgram) {
        geometryProgram = linkProgram(geometryVertex, geometryFragment);
        geomU = {
            glGetUniformLocation(geometryProgram, "transform"),
            glGetUniformLocation(geometryProgram, "viewport"),
            glGetUniformLocation(geometryProgram, "origin"),
            glGetUniformLocation(geometryProgram, "depthBias")
        };
    }
    bindCommonUniforms(geometryProgram, geomU.transform, geomU.viewport, geomU.origin, camera, viewport, origin);
    glUniform1f(geomU.depthBias, depthBias);
    if (depthTest) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
    } else {
        glDisable(GL_DEPTH_TEST);
    }
    constexpr GLsizei corners = 4;
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, corners, static_cast<GLsizei>(count));
}

unsigned WorldBatch::queryDepthFormat(unsigned source) {
    return depthFormatImpl(source);
}

void WorldBatch::copyDepth(const Viewport& bounds, unsigned source) {
    const GLenum current = queryDepthFormat(source);
    if (!depthTexture || width != bounds[2] || height != bounds[3] || current != format) {
        glDeleteTextures(1, &depthTexture);
        glGenTextures(1, &depthTexture);
        glBindTexture(GL_TEXTURE_2D, depthTexture);
        width = bounds[2];
        height = bounds[3];
        format = current;
        glTexStorage2D(GL_TEXTURE_2D, 1, format, width, height);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        if (!depthTarget) glGenFramebuffers(1, &depthTarget);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, depthTarget);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depthTexture, 0);
        if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            glDeleteTextures(1, &depthTexture);
            depthTexture = 0;
            throw Error("render_depth", "无法创建场景深度副本");
        }
    } else {
        glBindTexture(GL_TEXTURE_2D, depthTexture);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, depthTarget);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, source);
    glBlitFramebuffer(bounds[0], bounds[1], bounds[0] + width, bounds[1] + height,
        0, 0, width, height, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, source);
    glBindSampler(0, 0);
}

std::optional<WorldBatch::Viewport> WorldBatch::viewport() {
    if (eglGetCurrentContext() == EGL_NO_CONTEXT) return {};
    Viewport bounds;
    glGetIntegerv(GL_VIEWPORT, bounds.data());
    if (bounds[2] == 0 || bounds[3] == 0) return {};
    return bounds;
}

bool WorldBatch::overlayTargetReady() {
    return eglGetCurrentContext() != EGL_NO_CONTEXT && probeOverlayTarget() == OverlayTargetError::Ok;
}

std::array<int, 2> WorldBatch::surface(const Viewport& viewport) {
    const EGLDisplay display = eglGetCurrentDisplay();
    const EGLSurface target = eglGetCurrentSurface(EGL_DRAW);
    if (target == EGL_NO_SURFACE) return {viewport[2], viewport[3]};
    EGLint width, height;
    if (eglQuerySurface(display, target, EGL_WIDTH, &width) != EGL_TRUE ||
        eglQuerySurface(display, target, EGL_HEIGHT, &height) != EGL_TRUE)
        throw Error("render_surface", "读取世界渲染表面尺寸失败");
    return {width, height};
}

void WorldBatch::draw(const game::CameraSnapshot::View& camera, const ChunkGrid::Frame& grid, const Viewport& viewport) {
    selectContext();
    const Pass pass;
    const ChunkGrid::Point& center = grid.section;
    const std::array<float, 3> origin{
        center.x * ChunkGrid::edge - camera.eye[0],
        center.y * ChunkGrid::edge - camera.eye[1],
        center.z * ChunkGrid::edge - camera.eye[2]
    };
    if (grid.mode != ChunkGrid::Mode::Wire) {
        if (!surfaceProgram) {
            surfaceProgram = linkProgram(surfaceVertex, surfaceFragment);
            surfU = {
                glGetUniformLocation(surfaceProgram, "transform"),
                glGetUniformLocation(surfaceProgram, "viewport"),
                glGetUniformLocation(surfaceProgram, "origin"),
                glGetUniformLocation(surfaceProgram, "depth"),
                glGetUniformLocation(surfaceProgram, "scene")
            };
        }
        copyDepth(viewport, pass.draw);
        bindCommonUniforms(surfaceProgram, surfU.transform, surfU.viewport, surfU.origin, camera, viewport, origin);
        GLfloat range[2], clear;
        glGetFloatv(GL_DEPTH_RANGE, range);
        glGetFloatv(GL_DEPTH_CLEAR_VALUE, &clear);
        glUniform3f(surfU.depth, range[0], range[1], clear);
        glUniform1i(surfU.scene, 0);
        glBindVertexArray(0);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    if (grid.mode == ChunkGrid::Mode::Surface) return;
    if (!gridStream.array) initializeGrid();
    glBindVertexArray(gridStream.array);
    constexpr float gridDepthBias = 0.0001f;
    drawInstances(camera, viewport, origin, gridDepthBias, ChunkGrid::count);
}

void WorldBatch::drawGeometry(const game::CameraSnapshot::View& camera, const std::vector<Primitive>& primitives,
                              const Viewport& viewport, bool depthTest, bool additive) {
    selectContext();
    instances.clear();
    instances.reserve(primitives.size());
    for (const Primitive& primitive : primitives) {
        // Subtract the eye in double precision before converting world coordinates to GPU floats.
        const auto relative = [&](size_t start) -> std::array<float, 3> {
            return {static_cast<float>(primitive.points[start] - camera.eye[0]),
                    static_cast<float>(primitive.points[start + 1] - camera.eye[1]),
                    static_cast<float>(primitive.points[start + 2] - camera.eye[2])};
        };
        instances.push_back({relative(0), relative(3), relative(6), rgba(primitive.color),
                             primitive.width, primitive.triangle});
    }
    const Pass pass;
    if (additive) glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
    if (!scriptStream.array) initializeStream(scriptStream);
    glBindVertexArray(scriptStream.array);
    glBindBuffer(GL_ARRAY_BUFFER, scriptStream.buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(Instance) * instances.size(), instances.data(), GL_STREAM_DRAW);
    drawInstances(camera, viewport, {}, 0.0f, instances.size(), depthTest);
}

}
