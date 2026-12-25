#include "WorldBatch.h"
#include "Pass.h"
#include "ShaderProgram.h"
#include "building/BlockTransform.h"
#include <GLES3/gl3.h>
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace infinite::render {
namespace {

constexpr int chunkEdge = 16;
constexpr size_t maxChunkRebuildsPerFrame = 16;
constexpr size_t maxGpuProjectionChunks = 384;

constexpr char projectionVertex[] = R"GLSL(#version 300 es
precision highp float;
precision highp int;
layout(location=0) in vec3 inOrigin;
layout(location=1) in vec3 inAxisU;
layout(location=2) in vec3 inAxisV;
layout(location=3) in vec4 inUvRect;
layout(location=4) in vec4 inTint;
layout(location=5) in float inShade;
layout(location=6) in uint inLayer;
layout(location=7) in uint inFlags;
uniform mat4 transform;
uniform vec3 chunkOffset;
out vec2 vUv;
out vec2 vLocal;
out vec4 vTint;
flat out float vShade;
flat out uint vLayer;
flat out uint vFlags;
void main() {
    float cx = float(gl_VertexID & 1);
    float cy = float((gl_VertexID >> 1) & 1);
    vec3 pos = chunkOffset + inOrigin + inAxisU * cx + inAxisV * cy;
    gl_Position = transform * vec4(pos, 1.0);
    vUv = mix(inUvRect.xy, inUvRect.zw, vec2(cx, 1.0 - cy));
    vLocal = vec2(cx, cy);
    vTint = inTint;
    vShade = inShade;
    vLayer = inLayer;
    vFlags = inFlags;
}
)GLSL";

// Solid opaque blocks never call discard, preserving early-Z on mobile GPUs.
constexpr char projectionSolidDepthFragment[] = R"GLSL(#version 300 es
precision mediump float;
out vec4 pixel;
void main() {
    pixel = vec4(0.0);
}
)GLSL";

constexpr char projectionSolidColorFragment[] = R"GLSL(#version 300 es
precision mediump float;
precision highp int;
uniform highp sampler2DArray blockTextures;
uniform int textureReady;
uniform float opacity;
in vec2 vUv;
in vec2 vLocal;
in vec4 vTint;
flat in float vShade;
flat in uint vLayer;
flat in uint vFlags;
out vec4 pixel;
void main() {
    if ((vFlags & 1u) != 0u) {
        float edge = min(min(vLocal.x, 1.0 - vLocal.x), min(vLocal.y, 1.0 - vLocal.y));
        float stripe = step(0.55, fract((vLocal.x + vLocal.y) * 5.0));
        float boost = edge < 0.07 ? 1.18 : (0.86 + 0.14 * stripe);
        float warnAlpha = clamp(max(opacity, 0.50), 0.50, 0.86);
        if (edge < 0.07) warnAlpha = min(0.95, warnAlpha + 0.18);
        pixel = vec4(clamp(vTint.rgb * vShade * boost, 0.0, 1.0), warnAlpha);
        return;
    }
    if (textureReady != 0 && vLayer > 0u) {
        vec4 tex = texture(blockTextures, vec3(vUv, float(vLayer)));
        vec3 lit = clamp(tex.rgb * vTint.rgb * vShade, 0.0, 1.0);
        pixel = vec4(lit, opacity);
        return;
    }
    vec2 cell = floor(clamp(vLocal, vec2(0.0), vec2(0.999)) * 4.0);
    float checker = mod(cell.x + cell.y, 2.0) < 1.0 ? 0.94 : 1.04;
    pixel = vec4(clamp(vTint.rgb * vShade * checker, 0.0, 1.0), opacity);
}
)GLSL";

constexpr char projectionCutoutDepthFragment[] = R"GLSL(#version 300 es
precision mediump float;
precision highp int;
uniform highp sampler2DArray blockTextures;
uniform int textureReady;
in vec2 vUv;
flat in uint vLayer;
out vec4 pixel;
void main() {
    if (textureReady != 0 && vLayer > 0u) {
        if (texture(blockTextures, vec3(vUv, float(vLayer))).a < 0.12) discard;
    }
    pixel = vec4(0.0);
}
)GLSL";

constexpr char projectionCutoutColorFragment[] = R"GLSL(#version 300 es
precision mediump float;
precision highp int;
uniform highp sampler2DArray blockTextures;
uniform int textureReady;
uniform float opacity;
in vec2 vUv;
in vec2 vLocal;
in vec4 vTint;
flat in float vShade;
flat in uint vLayer;
out vec4 pixel;
void main() {
    if (textureReady != 0 && vLayer > 0u) {
        vec4 tex = texture(blockTextures, vec3(vUv, float(vLayer)));
        if (tex.a < 0.12) discard;
        vec3 lit = clamp(tex.rgb * vTint.rgb * vShade, 0.0, 1.0);
        pixel = vec4(lit, tex.a * opacity);
        return;
    }
    vec3 lit = clamp(vTint.rgb * vShade, 0.0, 1.0);
    pixel = vec4(lit, opacity);
}
)GLSL";

constexpr char projectionOutlineVertex[] = R"GLSL(#version 300 es
precision highp float;
layout(location=0) in vec3 inPos;
layout(location=1) in vec4 inColor;
uniform mat4 transform;
uniform vec3 chunkOffset;
out vec4 vColor;
void main() {
    vec4 clip = transform * vec4(chunkOffset + inPos, 1.0);
    clip.z -= 0.0004 * clip.w;
    gl_Position = clip;
    vColor = inColor;
}
)GLSL";

constexpr char projectionOutlineFragment[] = R"GLSL(#version 300 es
precision mediump float;
uniform float alphaScale;
in vec4 vColor;
out vec4 pixel;
void main() {
    pixel = vec4(vColor.rgb, vColor.a * alphaScale);
}
)GLSL";

struct ProjectionGlGuard {
    GLint previousArray = 0;
    GLint previousUnpack = 4;
    GLint previousFrontFace = GL_CCW;
    GLint previousCullFace = GL_BACK;
    ProjectionGlGuard() {
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &previousArray);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &previousUnpack);
        glGetIntegerv(GL_FRONT_FACE, &previousFrontFace);
        glGetIntegerv(GL_CULL_FACE_MODE, &previousCullFace);
    }
    ~ProjectionGlGuard() {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D_ARRAY, static_cast<GLuint>(previousArray));
        glPixelStorei(GL_UNPACK_ALIGNMENT, previousUnpack);
        glFrontFace(static_cast<GLenum>(previousFrontFace));
        glCullFace(static_cast<GLenum>(previousCullFace));
    }
};

struct FrustumPlanes {
    std::array<std::array<float, 4>, 6> planes{};
    explicit FrustumPlanes(const std::array<float, 16>& m) {
        const auto row = [&](int r) -> std::array<float, 4> {
            return {m[r], m[4 + r], m[8 + r], m[12 + r]};
        };
        const auto r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
        const auto make = [](const std::array<float, 4>& a, const std::array<float, 4>& b, float sign) {
            return std::array<float, 4>{a[0] + sign * b[0], a[1] + sign * b[1], a[2] + sign * b[2], a[3] + sign * b[3]};
        };
        planes[0] = make(r3, r0, 1.0f);  // left
        planes[1] = make(r3, r0, -1.0f); // right
        planes[2] = make(r3, r1, 1.0f);  // bottom
        planes[3] = make(r3, r1, -1.0f); // top
        planes[4] = make(r3, r2, 1.0f);  // near
        planes[5] = make(r3, r2, -1.0f); // far
    }
    bool intersectsBox(float minX, float minY, float minZ, float maxX, float maxY, float maxZ) const {
        for (const std::array<float, 4>& p : planes) {
            const float px = p[0] >= 0.0f ? maxX : minX;
            const float py = p[1] >= 0.0f ? maxY : minY;
            const float pz = p[2] >= 0.0f ? maxZ : minZ;
            if (p[0] * px + p[1] * py + p[2] * pz + p[3] < 0.0f) return false;
        }
        return true;
    }
};

void bindQuadAttributes(GLuint vbo) {
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    constexpr GLsizei stride = sizeof(ProjectionQuad);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(ProjectionQuad, origin)));
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(ProjectionQuad, axisU)));
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(ProjectionQuad, axisV)));
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(ProjectionQuad, uvRect)));
    glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(ProjectionQuad, tint)));
    glVertexAttribPointer(5, 1, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(ProjectionQuad, shade)));
    glVertexAttribIPointer(6, 1, GL_UNSIGNED_INT, stride, reinterpret_cast<const void*>(offsetof(ProjectionQuad, layer)));
    glVertexAttribIPointer(7, 1, GL_UNSIGNED_INT, stride, reinterpret_cast<const void*>(offsetof(ProjectionQuad, flags)));
}

void bindOutlineAttributes(GLuint vbo) {
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    constexpr GLsizei stride = sizeof(ProjectionOutlineVertex);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(ProjectionOutlineVertex, position)));
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, reinterpret_cast<const void*>(offsetof(ProjectionOutlineVertex, color)));
}

template<typename T>
void uploadStaticBuffer(unsigned& vbo, uint32_t& count, const std::vector<T>& data) {
    count = static_cast<uint32_t>(data.size());
    if (count == 0u) {
        if (vbo != 0u) {
            glDeleteBuffers(1, &vbo);
            vbo = 0u;
        }
        return;
    }
    if (vbo == 0u) glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(data.size() * sizeof(T)), data.data(), GL_STATIC_DRAW);
}

struct VisibleChunk {
    uint32_t dirIndex;
    float distSq;
    std::array<float, 3> offset;
};

} // namespace

void WorldBatch::ensureProjectionTargets() {
    if (!projectionSolidProgram) {
        projectionSolidProgram = linkProgram(projectionVertex, projectionSolidColorFragment);
        projectionSolidDepthProgram = linkProgram(projectionVertex, projectionSolidDepthFragment);
        projectionCutoutProgram = linkProgram(projectionVertex, projectionCutoutColorFragment);
        projectionCutoutDepthProgram = linkProgram(projectionVertex, projectionCutoutDepthFragment);
        projectionOutlineProgram = linkProgram(projectionOutlineVertex, projectionOutlineFragment);
        const auto cacheQuad = [](unsigned prog) {
            return ProjectionUniforms{
                glGetUniformLocation(prog, "transform"),
                glGetUniformLocation(prog, "chunkOffset"),
                glGetUniformLocation(prog, "blockTextures"),
                glGetUniformLocation(prog, "textureReady"),
                glGetUniformLocation(prog, "opacity")
            };
        };
        projSolidU = cacheQuad(projectionSolidProgram);
        projSolidDepthU = cacheQuad(projectionSolidDepthProgram);
        projCutoutU = cacheQuad(projectionCutoutProgram);
        projCutoutDepthU = cacheQuad(projectionCutoutDepthProgram);
        projOutlineU = OutlineUniforms{
            glGetUniformLocation(projectionOutlineProgram, "transform"),
            glGetUniformLocation(projectionOutlineProgram, "chunkOffset"),
            glGetUniformLocation(projectionOutlineProgram, "alphaScale")
        };
    }
    if (!projectionArray) {
        glGenVertexArrays(1, &projectionArray);
        glBindVertexArray(projectionArray);
        for (GLuint idx = 0; idx < 8; ++idx) {
            glVertexAttribDivisor(idx, 1);
            glEnableVertexAttribArray(idx);
        }
    }
    if (!projectionOutlineArray) {
        glGenVertexArrays(1, &projectionOutlineArray);
        glBindVertexArray(projectionOutlineArray);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
    }
}

void WorldBatch::clearProjectionChunks() {
    for (auto& [_, gpu] : projectionChunks) {
        if (gpu.solidVbo) glDeleteBuffers(1, &gpu.solidVbo);
        if (gpu.cutoutVbo) glDeleteBuffers(1, &gpu.cutoutVbo);
        if (gpu.mismatchVbo) glDeleteBuffers(1, &gpu.mismatchVbo);
        if (gpu.outlineVbo) glDeleteBuffers(1, &gpu.outlineVbo);
    }
    projectionChunks.clear();
    projectionRenderId = 0;
}

void WorldBatch::uploadProjectionTexturePack(const ProjectionTexturePack& pack) {
    if (pack.version == projectionTextureVersion && projectionTexture != 0) return;
    if (pack.tileSize <= 0 || pack.layerCount <= 0 || pack.rgbaLayers.empty()) return;
    if (projectionTexture) {
        glDeleteTextures(1, &projectionTexture);
        projectionTexture = 0;
    }
    glGenTextures(1, &projectionTexture);
    glBindTexture(GL_TEXTURE_2D_ARRAY, projectionTexture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_RGBA8, pack.tileSize, pack.tileSize, pack.layerCount);
    glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, pack.tileSize, pack.tileSize, pack.layerCount,
        GL_RGBA, GL_UNSIGNED_BYTE, pack.rgbaLayers.data());
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    projectionTextureVersion = pack.version;
    projectionTileSize = pack.tileSize;
    projectionLayerCount = pack.layerCount;
}

void WorldBatch::drawProjectionChunks(const game::CameraSnapshot::View& camera,
                                      building::ChunkedProjection& projection,
                                      building::Document::Position origin,
                                      const building::ProjectionSettings& settings,
                                      uint64_t renderId,
                                      const ProjectionTexturePack* textures,
                                      const Viewport& viewport) {
    const building::ChunkedBlueprint& blueprint = projection.blueprint();
    const std::vector<building::ChunkedBlueprint::ChunkMeta>& chunks = blueprint.chunks();
    if (chunks.empty()) return;
    selectContext();
    const Pass pass;
    const ProjectionGlGuard glGuard;
    ensureProjectionTargets();
    if (textures != nullptr) uploadProjectionTexturePack(*textures);

    if (projectionRenderId != renderId) {
        clearProjectionChunks();
        projectionRenderId = renderId;
    }

    const building::BlockTransform xform(settings.rotateX, settings.rotateY, blueprint.minimum(), blueprint.maximum());
    const building::Document::Position effOrigin = xform.effectiveOrigin(origin);
    const FrustumPlanes frustum(camera.matrix);
    const double range = static_cast<double>(settings.rangeChunks * chunkEdge);
    const double rangeSq = range * range;
    const int64_t bottom = int64_t{origin[1]} + xform.anchoredMin()[1];
    const double eyeX = static_cast<double>(camera.eye[0]);
    const double eyeY = static_cast<double>(camera.eye[1]);
    const double eyeZ = static_cast<double>(camera.eye[2]);

    std::vector<VisibleChunk> visible;
    visible.reserve(std::min<size_t>(chunks.size(), 256));

    const auto considerChunk = [&](uint32_t dirIdx) {
        const std::array<int32_t, 3> coord = xform.applyCoord(chunks[dirIdx].coord);
        const int64_t wx = int64_t{effOrigin[0]} + int64_t{coord[0]} * chunkEdge;
        const int64_t wy = int64_t{effOrigin[1]} + int64_t{coord[1]} * chunkEdge;
        const int64_t wz = int64_t{effOrigin[2]} + int64_t{coord[2]} * chunkEdge;
        if (!settings.chunkIntersectsLayer(wy, bottom)) return;
        const double dx = eyeX - std::clamp(eyeX, static_cast<double>(wx), static_cast<double>(wx + chunkEdge));
        const double dz = eyeZ - std::clamp(eyeZ, static_cast<double>(wz), static_cast<double>(wz + chunkEdge));
        const double hDistSq = dx * dx + dz * dz;
        if (hDistSq > rangeSq) return;
        const float ox = static_cast<float>(static_cast<double>(wx) - eyeX);
        const float oy = static_cast<float>(static_cast<double>(wy) - eyeY);
        const float oz = static_cast<float>(static_cast<double>(wz) - eyeZ);
        if (!frustum.intersectsBox(ox - 0.1f, oy - 0.1f, oz - 0.1f, ox + 16.1f, oy + 16.1f, oz + 16.1f)) return;
        const double dy = eyeY - std::clamp(eyeY, static_cast<double>(wy), static_cast<double>(wy + chunkEdge));
        visible.push_back({dirIdx, static_cast<float>(hDistSq + dy * dy), {ox, oy, oz}});
    };

    const building::Document::Position rotMin = xform.transformedMin();
    const building::Document::Position rotMax = xform.transformedMax();
    const int32_t bpMinCx = building::ChunkedBlueprint::floorDiv16(rotMin[0]);
    const int32_t bpMaxCx = building::ChunkedBlueprint::floorDiv16(rotMax[0]);
    const int32_t bpMinCy = building::ChunkedBlueprint::floorDiv16(rotMin[1]);
    const int32_t bpMaxCy = building::ChunkedBlueprint::floorDiv16(rotMax[1]);
    const int32_t bpMinCz = building::ChunkedBlueprint::floorDiv16(rotMin[2]);
    const int32_t bpMaxCz = building::ChunkedBlueprint::floorDiv16(rotMax[2]);
    const int32_t eyeRelX = static_cast<int32_t>(std::floor(eyeX)) - effOrigin[0];
    const int32_t eyeRelZ = static_cast<int32_t>(std::floor(eyeZ)) - effOrigin[2];
    const int32_t eyeCx = building::ChunkedBlueprint::floorDiv16(eyeRelX);
    const int32_t eyeCz = building::ChunkedBlueprint::floorDiv16(eyeRelZ);
    const int32_t winMinCx = std::max(bpMinCx, eyeCx - settings.rangeChunks - 1);
    const int32_t winMaxCx = std::min(bpMaxCx, eyeCx + settings.rangeChunks + 1);
    const int32_t winMinCz = std::max(bpMinCz, eyeCz - settings.rangeChunks - 1);
    const int32_t winMaxCz = std::min(bpMaxCz, eyeCz + settings.rangeChunks + 1);
    if (winMinCx > winMaxCx || winMinCz > winMaxCz || bpMinCy > bpMaxCy) return;

    const uint64_t spanX = static_cast<uint64_t>(int64_t{winMaxCx} - winMinCx + 1);
    const uint64_t spanY = static_cast<uint64_t>(int64_t{bpMaxCy} - bpMinCy + 1);
    const uint64_t spanZ = static_cast<uint64_t>(int64_t{winMaxCz} - winMinCz + 1);
    const bool scanAll = chunks.size() <= spanX * spanY * spanZ;
    if (scanAll) {
        for (uint32_t i = 0; i < static_cast<uint32_t>(chunks.size()); ++i) considerChunk(i);
    } else {
        for (int32_t cy = bpMinCy; cy <= bpMaxCy; ++cy) {
            const int64_t wy = int64_t{effOrigin[1]} + int64_t{cy} * chunkEdge;
            if (!settings.chunkIntersectsLayer(wy, bottom)) continue;
            for (int32_t cz = winMinCz; cz <= winMaxCz; ++cz) {
                for (int32_t cx = winMinCx; cx <= winMaxCx; ++cx) {
                    const std::array<int32_t, 3> origC = xform.inverseCoord({cx, cy, cz});
                    const std::optional<uint32_t> dir = blueprint.findChunk(origC[0], origC[1], origC[2]);
                    if (dir) considerChunk(*dir);
                }
            }
        }
    }
    if (visible.empty()) return;

    // Evict far GPU buffers when cache grows past the window budget.
    if (projectionChunks.size() > maxGpuProjectionChunks) {
        const double evictRange = static_cast<double>((settings.rangeChunks + 3) * chunkEdge);
        const double evictSq = evictRange * evictRange;
        for (auto it = projectionChunks.begin(); it != projectionChunks.end(); ) {
            const std::array<int32_t, 3> c = xform.applyCoord(chunks[it->first].coord);
            const double wx = static_cast<double>(int64_t{effOrigin[0]} + int64_t{c[0]} * chunkEdge);
            const double wz = static_cast<double>(int64_t{effOrigin[2]} + int64_t{c[2]} * chunkEdge);
            const double dx = eyeX - std::clamp(eyeX, wx, wx + chunkEdge);
            const double dz = eyeZ - std::clamp(eyeZ, wz, wz + chunkEdge);
            if (dx * dx + dz * dz > evictSq) {
                ProjectionChunkGpu& gpu = it->second;
                if (gpu.solidVbo) glDeleteBuffers(1, &gpu.solidVbo);
                if (gpu.cutoutVbo) glDeleteBuffers(1, &gpu.cutoutVbo);
                if (gpu.mismatchVbo) glDeleteBuffers(1, &gpu.mismatchVbo);
                if (gpu.outlineVbo) glDeleteBuffers(1, &gpu.outlineVbo);
                it = projectionChunks.erase(it);
            } else {
                ++it;
            }
        }
    }

    std::vector<uint32_t> visibleDirs(visible.size());
    for (size_t i = 0; i < visible.size(); ++i) visibleDirs[i] = visible[i].dirIndex;
    std::vector<uint32_t> versions;
    std::vector<uint32_t> missing;
    projection.queryVisibleVersions(visibleDirs, versions, missing);
    if (!missing.empty()) {
        std::vector<size_t> missingIdx;
        missingIdx.reserve(missing.size());
        for (size_t v = 0; v < visible.size(); ++v) {
            if (versions[v] == 0u) missingIdx.push_back(v);
        }
        std::sort(missingIdx.begin(), missingIdx.end(),
            [&](size_t a, size_t b) { return visible[a].distSq < visible[b].distSq; });
        std::vector<uint32_t> orderedMissing;
        orderedMissing.reserve(missingIdx.size());
        for (size_t v : missingIdx) orderedMissing.push_back(visible[v].dirIndex);
        projection.requestChunks(orderedMissing);
    }

    const uint64_t styleKey = settings.meshStyleKey();
    const uint64_t texVersion = textures != nullptr ? textures->version : 0ULL;
    std::vector<size_t> dirtyOrder;
    for (size_t v = 0; v < visible.size(); ++v) {
        if (versions[v] == 0u) continue;
        const auto git = projectionChunks.find(visible[v].dirIndex);
        if (git == projectionChunks.end() || !git->second.built || git->second.builtMatchVersion != versions[v] ||
            git->second.builtStyleKey != styleKey || git->second.builtTextureVersion != texVersion) {
            dirtyOrder.push_back(v);
        }
    }
    if (!dirtyOrder.empty()) {
        const size_t limit = std::min(dirtyOrder.size(), maxChunkRebuildsPerFrame);
        std::partial_sort(dirtyOrder.begin(), dirtyOrder.begin() + static_cast<std::ptrdiff_t>(limit), dirtyOrder.end(),
            [&](size_t a, size_t b) { return visible[a].distSq < visible[b].distSq; });
        for (size_t k = 0; k < limit; ++k) {
            const uint32_t dir = visible[dirtyOrder[k]].dirIndex;
            uint32_t builtVer = 0u;
            if (!projection.buildChunkMesh(dir, origin, settings, textures, projectionScratch, builtVer)) continue;
            ProjectionChunkGpu& gpu = projectionChunks[dir];
            uploadStaticBuffer(gpu.solidVbo, gpu.solidCount, projectionScratch.solidQuads);
            uploadStaticBuffer(gpu.cutoutVbo, gpu.cutoutCount, projectionScratch.cutoutQuads);
            uploadStaticBuffer(gpu.mismatchVbo, gpu.mismatchCount, projectionScratch.mismatchQuads);
            uploadStaticBuffer(gpu.outlineVbo, gpu.outlineCount, projectionScratch.outlineVertices);
            gpu.builtMatchVersion = builtVer;
            gpu.builtStyleKey = styleKey;
            gpu.builtTextureVersion = texVersion;
            gpu.built = true;
        }
    }

    std::vector<std::pair<const ProjectionChunkGpu*, std::array<float, 3>>> drawList;
    drawList.reserve(visible.size());
    bool anySolid = false, anyCutout = false, anyMismatch = false, anyOutline = false;
    for (const VisibleChunk& vc : visible) {
        const auto git = projectionChunks.find(vc.dirIndex);
        if (git == projectionChunks.end() || !git->second.built) continue;
        const ProjectionChunkGpu& gpu = git->second;
        anySolid = anySolid || gpu.solidCount > 0u;
        anyCutout = anyCutout || gpu.cutoutCount > 0u;
        anyMismatch = anyMismatch || gpu.mismatchCount > 0u;
        anyOutline = anyOutline || gpu.outlineCount > 0u;
        drawList.emplace_back(&gpu, vc.offset);
    }
    if (drawList.empty()) return;

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, pass.draw);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glEnable(GL_DEPTH_TEST);
    glFrontFace(GL_CCW);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, projectionTexture);
    glBindSampler(0, 0);

    const int hasTextures = (projectionTexture != 0 && projectionLayerCount > 1) ? 1 : 0;
    const float clampedOpacity = std::clamp(static_cast<float>(settings.opacity), 0.05f, 1.0f);

    glBindVertexArray(projectionArray);
    const auto drawQuads = [&](unsigned prog, const ProjectionUniforms& u, bool cull, bool useTex, bool useOpacity,
        auto pickBuffer) {
        if (cull) {
            glEnable(GL_CULL_FACE);
            glCullFace(GL_BACK);
        } else {
            glDisable(GL_CULL_FACE);
        }
        glUseProgram(prog);
        glUniformMatrix4fv(u.transform, 1, GL_FALSE, camera.matrix.data());
        if (useTex) {
            glUniform1i(u.blockTextures, 0);
            glUniform1i(u.textureReady, hasTextures);
        }
        if (useOpacity) glUniform1f(u.opacity, clampedOpacity);
        for (const auto& [gpu, offset] : drawList) {
            const auto [vbo, count] = pickBuffer(*gpu);
            if (count == 0u) continue;
            bindQuadAttributes(vbo);
            glUniform3fv(u.chunkOffset, 1, offset.data());
            glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(count));
        }
    };
    const auto solidBuf = [](const ProjectionChunkGpu& g) { return std::pair{g.solidVbo, g.solidCount}; };
    const auto cutoutBuf = [](const ProjectionChunkGpu& g) { return std::pair{g.cutoutVbo, g.cutoutCount}; };
    const auto mismatchBuf = [](const ProjectionChunkGpu& g) { return std::pair{g.mismatchVbo, g.mismatchCount}; };

    if (anySolid || anyCutout) {
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_LEQUAL);
        if (anySolid) drawQuads(projectionSolidDepthProgram, projSolidDepthU, true, false, false, solidBuf);
        if (anyCutout) drawQuads(projectionCutoutDepthProgram, projCutoutDepthU, false, true, false, cutoutBuf);

        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_FALSE);
        glDepthFunc(GL_EQUAL);
        if (anySolid) drawQuads(projectionSolidProgram, projSolidU, true, true, true, solidBuf);
        if (anyCutout) drawQuads(projectionCutoutProgram, projCutoutU, false, true, true, cutoutBuf);
    }

    if (anyMismatch) {
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_FALSE);
        glDepthFunc(GL_LEQUAL);
        glUseProgram(projectionSolidProgram);
        glUniform1i(projSolidU.textureReady, 0);
        drawQuads(projectionSolidProgram, projSolidU, true, false, true, mismatchBuf);
    }

    if (settings.outline && anyOutline) {
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_FALSE);
        glDepthFunc(GL_LEQUAL);
        glLineWidth(1.5f);
        glBindVertexArray(projectionOutlineArray);
        glUseProgram(projectionOutlineProgram);
        glUniformMatrix4fv(projOutlineU.transform, 1, GL_FALSE, camera.matrix.data());
        glUniform1f(projOutlineU.alphaScale, std::clamp(clampedOpacity, 0.25f, 1.0f));
        for (const auto& [gpu, offset] : drawList) {
            if (gpu->outlineCount == 0u) continue;
            bindOutlineAttributes(gpu->outlineVbo);
            glUniform3fv(projOutlineU.chunkOffset, 1, offset.data());
            glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(gpu->outlineCount));
        }
    }
}

}
