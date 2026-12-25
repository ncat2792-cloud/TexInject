#include "ActorModelCapture.h"
#include "ActorComponents.h"
#include "EngineTypes.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>

namespace infinite::game {
namespace {

// Verified 3.10.5 ARM64 layout offsets from ActorModelMesh_submit / ActorModelBone_cubeQuads / ActorModelBone_indexedQuads.
constexpr size_t meshActiveOffset = 0x00;
constexpr size_t meshBonesBeginOffset = 0x08;
constexpr size_t meshBonesEndOffset = 0x10;
constexpr size_t meshBoneMatricesBeginOffset = 0x6e0;
constexpr size_t meshBoneMatricesEndOffset = 0x6e8;
constexpr size_t matrixBytes = 64;

constexpr size_t boneCubesBeginOffset = 0xc8;
constexpr size_t boneCubesEndOffset = 0xd0;
constexpr size_t cubeStride = 0x118;
constexpr size_t cubeQuadsBeginOffset = 0x30;
constexpr size_t cubeQuadsEndOffset = 0x38;
constexpr size_t quadStride = 0x68;
constexpr std::array<size_t, 4> quadVertexOffsets{0x00, 0x14, 0x28, 0x3c};

constexpr size_t bonePolyPosBeginOffset = 0xf8;
constexpr size_t bonePolyPosEndOffset = 0x100;
constexpr size_t polyPosStride = 0x0c;
constexpr size_t bonePolyUvBeginOffset = 0x128;
constexpr size_t bonePolyUvEndOffset = 0x130;
constexpr size_t polyUvStride = 0x08;
constexpr size_t bonePolyQuadsBeginOffset = 0x158;
constexpr size_t bonePolyQuadsEndOffset = 0x160;
constexpr size_t polyQuadStride = 0x30;
constexpr std::array<size_t, 4> polyQuadIndexOffsets{0x00, 0x0c, 0x18, 0x24};
constexpr size_t bonePolyScaleUvFlagOffset = 0x170;
constexpr size_t bonePolyUvScaleUOffset = 0x198;
constexpr size_t bonePolyUvScaleVOffset = 0x19c;

// Verified 3.10.5 ARM64 layout offsets from ActorModelTextureParams / MceTextureOGL_bind / upload.
constexpr size_t textureControlOffset = 0x08;
constexpr size_t textureReadyFlagOffset = 0x12;
constexpr size_t textureResourceOffset = 0x18;
constexpr size_t textureResourceTypeOffset = 0xe8;
constexpr size_t textureObjectOffset = 0x08;
constexpr size_t textureWidthOffset = 0x00;
constexpr size_t textureHeightOffset = 0x04;
constexpr size_t textureGlNameOffset = 0xa4;
constexpr size_t textureGlTargetOffset = 0xa8;
constexpr size_t textureBackendTypeOffset = 0xb8;
constexpr uint32_t glTexture2DTarget = 0x0de1U;
constexpr int32_t maxTextureDimension = 4096;

constexpr size_t minFullBodyBones = 6;
constexpr size_t maxPoseFaces = 4096;
constexpr float minBoneBasisSq = 1e-10f;
constexpr float minCubeThickness = 0.025f;

std::array<float, 3> sub3(const std::array<float, 3>& a, const std::array<float, 3>& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

float dot3(const std::array<float, 3>& a, const std::array<float, 3>& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

std::array<float, 3> cross3(const std::array<float, 3>& a, const std::array<float, 3>& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

bool normalize3(std::array<float, 3>& v) {
    const float len = std::sqrt(dot3(v, v));
    if (!std::isfinite(len) || len <= 1e-5f) return false;
    v[0] /= len;
    v[1] /= len;
    v[2] /= len;
    return true;
}

bool finiteMatrix(const float* matrix) {
    for (size_t i = 0; i < 16; ++i) {
        if (!std::isfinite(matrix[i])) return false;
    }
    return true;
}

std::array<float, 3> transformPoint(const std::array<float, 16>& m, const float* p) {
    return {
        m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12],
        m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13],
        m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14]
    };
}

float clampUv(float value) {
    return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
}

bool validSpan(const unsigned char* begin, const unsigned char* end, size_t stride, size_t& count) {
    if (!begin || !end || end < begin) return false;
    const size_t bytes = static_cast<size_t>(end - begin);
    if (bytes % stride != 0) return false;
    count = bytes / stride;
    return true;
}

void emitQuad(const std::array<std::array<float, 3>, 4>& v,
              const std::array<std::array<float, 2>, 4>& uv,
              uint32_t entityId, uint32_t skinTexture,
              std::vector<render::ModelTriangle>& output, size_t limit) {
    if (output.size() + 2 > limit) return;
    output.push_back({v[0], v[1], v[2], entityId, uv[0], uv[1], uv[2], skinTexture});
    output.push_back({v[0], v[2], v[3], entityId, uv[0], uv[2], uv[3], skinTexture});
}

void appendBoneQuads(const void* bone, const std::array<float, 16>& matrix,
                     std::vector<std::array<std::array<float, 3>, 4>>& faces, size_t limit) {
    const unsigned char* cubesBegin = field<const unsigned char*>(bone, boneCubesBeginOffset);
    const unsigned char* cubesEnd = field<const unsigned char*>(bone, boneCubesEndOffset);
    size_t cubeCount = 0;
    if (validSpan(cubesBegin, cubesEnd, cubeStride, cubeCount)) {
        for (size_t c = 0; c < cubeCount && faces.size() < limit; ++c) {
            const unsigned char* cube = cubesBegin + c * cubeStride;
            const unsigned char* quadsBegin = field<const unsigned char*>(cube, cubeQuadsBeginOffset);
            const unsigned char* quadsEnd = field<const unsigned char*>(cube, cubeQuadsEndOffset);
            size_t quadCount = 0;
            if (!validSpan(quadsBegin, quadsEnd, quadStride, quadCount)) continue;
            for (size_t q = 0; q < quadCount && faces.size() < limit; ++q) {
                const unsigned char* quad = quadsBegin + q * quadStride;
                std::array<std::array<float, 3>, 4> verts{};
                for (size_t v = 0; v < 4; ++v) {
                    float raw[3];
                    std::memcpy(raw, quad + quadVertexOffsets[v], sizeof(raw));
                    verts[v] = transformPoint(matrix, raw);
                }
                faces.push_back(verts);
            }
        }
    }
    const unsigned char* polyBegin = field<const unsigned char*>(bone, bonePolyQuadsBeginOffset);
    const unsigned char* polyEnd = field<const unsigned char*>(bone, bonePolyQuadsEndOffset);
    const unsigned char* posBegin = field<const unsigned char*>(bone, bonePolyPosBeginOffset);
    const unsigned char* posEnd = field<const unsigned char*>(bone, bonePolyPosEndOffset);
    size_t polyCount = 0, posCount = 0;
    if (!validSpan(polyBegin, polyEnd, polyQuadStride, polyCount) ||
        !validSpan(posBegin, posEnd, polyPosStride, posCount) || posCount == 0) return;
    for (size_t p = 0; p < polyCount && faces.size() < limit; ++p) {
        const unsigned char* poly = polyBegin + p * polyQuadStride;
        std::array<std::array<float, 3>, 4> verts{};
        bool ok = true;
        for (size_t v = 0; v < 4; ++v) {
            const uint32_t index = field<uint32_t>(poly, polyQuadIndexOffsets[v]);
            if (index >= posCount) { ok = false; break; }
            float raw[3];
            std::memcpy(raw, posBegin + static_cast<size_t>(index) * polyPosStride, sizeof(raw));
            verts[v] = transformPoint(matrix, raw);
        }
        if (ok) faces.push_back(verts);
    }
}

void appendExtractedCube(const std::array<std::array<float, 3>, 24>& points, size_t pointCount,
                         const std::array<float, 3>& uHat, const std::array<float, 3>& vHat,
                         const std::array<float, 3>& wHat, std::vector<render::ModelCube>& cubesOut) {
    const std::array<float, 3>& ref = points[0];
    float minU = 0.0f, maxU = 0.0f, minV = 0.0f, maxV = 0.0f, minW = 0.0f, maxW = 0.0f;
    for (size_t i = 1; i < pointCount; ++i) {
        const std::array<float, 3> d = sub3(points[i], ref);
        const float pu = dot3(d, uHat);
        const float pv = dot3(d, vHat);
        const float pw = dot3(d, wHat);
        minU = std::min(minU, pu);
        maxU = std::max(maxU, pu);
        minV = std::min(minV, pv);
        maxV = std::max(maxV, pv);
        minW = std::min(minW, pw);
        maxW = std::max(maxW, pw);
    }
    const float extU = std::max(maxU - minU, minCubeThickness);
    const float extV = std::max(maxV - minV, minCubeThickness);
    const float extW = std::max(maxW - minW, minCubeThickness);
    const std::array<float, 3> origin{
        ref[0] + uHat[0] * minU + vHat[0] * minV + wHat[0] * minW,
        ref[1] + uHat[1] * minU + vHat[1] * minV + wHat[1] * minW,
        ref[2] + uHat[2] * minU + vHat[2] * minV + wHat[2] * minW
    };
    cubesOut.push_back({
        origin,
        {uHat[0] * extU, uHat[1] * extU, uHat[2] * extU},
        {vHat[0] * extV, vHat[1] * extV, vHat[2] * extV},
        {wHat[0] * extW, wHat[1] * extW, wHat[2] * extW}
    });
}

bool computeQuadBasis(const std::array<std::array<float, 3>, 4>& verts,
                      std::array<float, 3>& uHat, std::array<float, 3>& vHat, std::array<float, 3>& wHat) {
    std::array<float, 3> e1 = sub3(verts[1], verts[0]);
    const std::array<float, 3> e2 = sub3(verts[3], verts[0]);
    std::array<float, 3> normal = cross3(e1, e2);
    if (!normalize3(e1) || !normalize3(normal)) return false;
    std::array<float, 3> orthoV = cross3(normal, e1);
    if (!normalize3(orthoV)) return false;
    uHat = e1;
    vHat = orthoV;
    wHat = normal;
    return true;
}

void appendCubeQuads(const unsigned char* cube, const std::array<float, 16>& matrix,
                     uint32_t entityId, uint32_t skinTexture,
                     std::vector<render::ModelTriangle>& output, size_t limit,
                     std::vector<render::ModelCube>* cubesOut, size_t cubeLimit) {
    const unsigned char* quadsBegin = field<const unsigned char*>(cube, cubeQuadsBeginOffset);
    const unsigned char* quadsEnd = field<const unsigned char*>(cube, cubeQuadsEndOffset);
    size_t quadCount = 0;
    if (!validSpan(quadsBegin, quadsEnd, quadStride, quadCount)) return;
    const bool collectCube = cubesOut != nullptr && cubesOut->size() < cubeLimit;
    std::array<std::array<float, 3>, 24> cubePoints{};
    size_t cubePointCount = 0;
    bool hasBasis = false;
    std::array<float, 3> uHat{}, vHat{}, wHat{};

    for (size_t q = 0; q < quadCount; ++q) {
        const unsigned char* quad = quadsBegin + q * quadStride;
        std::array<std::array<float, 3>, 4> verts{};
        std::array<std::array<float, 2>, 4> uvs{};
        for (size_t v = 0; v < 4; ++v) {
            float raw[5];
            std::memcpy(raw, quad + quadVertexOffsets[v], sizeof(raw));
            verts[v] = transformPoint(matrix, raw);
            uvs[v] = {clampUv(raw[3]), clampUv(raw[4])};
            if (collectCube && cubePointCount < cubePoints.size()) cubePoints[cubePointCount++] = verts[v];
        }
        if (output.size() + 2 <= limit) emitQuad(verts, uvs, entityId, skinTexture, output, limit);
        if (collectCube && !hasBasis) hasBasis = computeQuadBasis(verts, uHat, vHat, wHat);
    }
    if (collectCube && hasBasis && cubePointCount >= 4) {
        appendExtractedCube(cubePoints, cubePointCount, uHat, vHat, wHat, *cubesOut);
    }
}

void appendPolyQuad(const unsigned char* poly, const unsigned char* posBegin, size_t posCount,
                    const unsigned char* uvBegin, size_t uvCount, float scaleU, float scaleV,
                    const std::array<float, 16>& matrix, uint32_t entityId, uint32_t skinTexture,
                    std::vector<render::ModelTriangle>& output, size_t limit) {
    std::array<std::array<float, 3>, 4> verts{};
    std::array<std::array<float, 2>, 4> uvs{};
    for (size_t v = 0; v < 4; ++v) {
        const size_t cornerOffset = polyQuadIndexOffsets[v];
        const uint32_t posIndex = field<uint32_t>(poly, cornerOffset);
        if (posIndex >= posCount) return;
        float raw[3];
        std::memcpy(raw, posBegin + static_cast<size_t>(posIndex) * polyPosStride, sizeof(raw));
        verts[v] = transformPoint(matrix, raw);
        if (uvBegin && uvCount > 0) {
            const uint32_t uvIndex = field<uint32_t>(poly, cornerOffset + 8U);
            if (uvIndex < uvCount) {
                float rawUv[2];
                std::memcpy(rawUv, uvBegin + static_cast<size_t>(uvIndex) * polyUvStride, sizeof(rawUv));
                uvs[v] = {clampUv(rawUv[0] * scaleU), clampUv(rawUv[1] * scaleV)};
            }
        }
    }
    emitQuad(verts, uvs, entityId, skinTexture, output, limit);
}

} // namespace

ActorModelCapture* ActorModelCapture::instance = nullptr;
thread_local bool ActorModelCapture::capturing = false;
thread_local bool ActorModelCapture::captureEntities = false;
thread_local bool ActorModelCapture::capturePlayer = false;
thread_local bool ActorModelCapture::captureDissolve = false;
thread_local ActorModelCapture::RenderScope* ActorModelCapture::activeScope = nullptr;

std::array<float, 16> ActorModelCapture::multiplyColumnMajor(const float* left, const float* right) {
    assert(left != nullptr && right != nullptr);
    std::array<float, 16> result{};
    for (size_t col = 0; col < 4; ++col) {
        const size_t colBase = col * 4;
        for (size_t row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (size_t k = 0; k < 4; ++k) {
                sum += left[k * 4 + row] * right[colBase + k];
            }
            result[colBase + row] = sum;
        }
    }
    return result;
}

bool ActorModelCapture::activeBoneMatrix(const float* matrix) {
    assert(matrix != nullptr);
    if (!finiteMatrix(matrix)) return false;
    // ActorModelPose_reset zeroes bone matrices for hidden bones.
    const float basisSq =
        matrix[0] * matrix[0] + matrix[1] * matrix[1] + matrix[2] * matrix[2] +
        matrix[4] * matrix[4] + matrix[5] * matrix[5] + matrix[6] * matrix[6] +
        matrix[8] * matrix[8] + matrix[9] * matrix[9] + matrix[10] * matrix[10];
    return basisSq > minBoneBasisSq;
}

void ActorModelCapture::appendBoneGeometry(const void* bone, const std::array<float, 16>& matrix,
                                           uint32_t entityId, std::vector<render::ModelTriangle>& output,
                                           size_t limit, std::vector<render::ModelCube>* cubesOut,
                                           size_t cubeLimit, uint32_t skinTexture) {
    assert(bone != nullptr);
    const unsigned char* cubesBegin = field<const unsigned char*>(bone, boneCubesBeginOffset);
    const unsigned char* cubesEnd = field<const unsigned char*>(bone, boneCubesEndOffset);
    size_t cubeCount = 0;
    if (validSpan(cubesBegin, cubesEnd, cubeStride, cubeCount)) {
        for (size_t c = 0; c < cubeCount; ++c) {
            const bool needTris = output.size() + 2 <= limit;
            const bool needCubes = cubesOut != nullptr && cubesOut->size() < cubeLimit;
            if (!needTris && !needCubes) break;
            appendCubeQuads(cubesBegin + c * cubeStride, matrix, entityId, skinTexture, output, limit, cubesOut, cubeLimit);
        }
    }

    const unsigned char* polyBegin = field<const unsigned char*>(bone, bonePolyQuadsBeginOffset);
    const unsigned char* polyEnd = field<const unsigned char*>(bone, bonePolyQuadsEndOffset);
    const unsigned char* posBegin = field<const unsigned char*>(bone, bonePolyPosBeginOffset);
    const unsigned char* posEnd = field<const unsigned char*>(bone, bonePolyPosEndOffset);
    size_t polyCount = 0;
    size_t posCount = 0;
    if (!validSpan(polyBegin, polyEnd, polyQuadStride, polyCount) ||
        !validSpan(posBegin, posEnd, polyPosStride, posCount) || posCount == 0) {
        return;
    }

    const unsigned char* uvBegin = field<const unsigned char*>(bone, bonePolyUvBeginOffset);
    const unsigned char* uvEnd = field<const unsigned char*>(bone, bonePolyUvEndOffset);
    size_t uvCount = 0;
    if (!validSpan(uvBegin, uvEnd, polyUvStride, uvCount)) {
        uvBegin = nullptr;
        uvCount = 0;
    }
    const bool scaleUv = field<uint8_t>(bone, bonePolyScaleUvFlagOffset) == 0;
    const float rawScaleU = scaleUv ? field<float>(bone, bonePolyUvScaleUOffset) : 1.0f;
    const float rawScaleV = scaleUv ? field<float>(bone, bonePolyUvScaleVOffset) : 1.0f;
    const float scaleU = std::isfinite(rawScaleU) ? rawScaleU : 1.0f;
    const float scaleV = std::isfinite(rawScaleV) ? rawScaleV : 1.0f;

    for (size_t p = 0; p < polyCount && output.size() + 2 <= limit; ++p) {
        appendPolyQuad(polyBegin + p * polyQuadStride, posBegin, posCount, uvBegin, uvCount,
            scaleU, scaleV, matrix, entityId, skinTexture, output, limit);
    }
}

void ActorModelCapture::install(Signatures& signatures, HookManager& hooks) {
    if (ready()) return;
    const uintptr_t dataDriven = signatures.resolve("DataDrivenRenderer_render");
    const uintptr_t mob = signatures.resolve("MobRenderer_render");
    const uintptr_t submit = signatures.resolve("ActorModelMesh_submit");
    actorFromData = signatures.resolve("ActorRenderData_getActor");
    worldMatrixStack = signatures.resolve("RenderContext_getWorldMatrixStack");
    matrixTop = signatures.resolve("MatrixStack_top");

    try {
        signatures.resolve("ActorModelTextureParams_hasPrimary");
        signatures.resolve("MceRenderContext_bindTexture");
        signatures.resolve("MceTexture_bindTexture");
        signatures.resolve("MceTextureOGL_bind");
        signatures.resolve("MceTextureOGL_upload");
        textureAbiReady = true;
    } catch (const Error&) {
        textureAbiReady = false;
    }

    instance = this;
    hooks.install(dataDriven, reinterpret_cast<void*>(&ActorModelCapture::dataDrivenRenderHook), &originalDataDriven);
    hooks.install(mob, reinterpret_cast<void*>(&ActorModelCapture::mobRenderHook), &originalMob);
    hooks.install(submit, reinterpret_cast<void*>(&ActorModelCapture::meshSubmitHook), &originalSubmit);
    installed.store(true, std::memory_order_release);
}

void ActorModelCapture::beginFrame(bool entitiesActive, bool playerActive, bool dissolveActive) {
    seenActors.clear();
    seenEntityMeshes.clear();
    localPoseMeshes.clear();
    localPoseBoneCount = 0;
    localEntityBoneCount = 0;
    frameTriangles.clear();
    localEntityTriangles.clear();
    playerPoseFaces.clear();
    frameActors.clear();
    const bool ok = ready();
    captureEntities = entitiesActive && ok;
    capturePlayer = playerActive && ok;
    captureDissolve = dissolveActive && ok;
    capturing = captureEntities || capturePlayer || captureDissolve;
}

std::shared_ptr<PlayerRender::FrozenPose> ActorModelCapture::takeLocalPose(std::array<float, 3> eye) {
    if (localPoseBoneCount < minFullBodyBones || playerPoseFaces.empty()) {
        playerPoseFaces.clear();
        return nullptr;
    }
    auto pose = std::make_shared<PlayerRender::FrozenPose>();
    pose->eye = eye;
    pose->faces = std::move(playerPoseFaces);
    playerPoseFaces.clear();
    pose->edges.reserve(pose->faces.size() * 4);
    for (const auto& face : pose->faces) {
        for (size_t i = 0; i < 4; ++i) {
            std::array<float, 3> a = face[i];
            std::array<float, 3> b = face[(i + 1) % 4];
            if (a == b) continue;
            if (b < a) std::swap(a, b);
            pose->edges.push_back({a, b});
        }
    }
    std::sort(pose->edges.begin(), pose->edges.end());
    pose->edges.erase(std::unique(pose->edges.begin(), pose->edges.end()), pose->edges.end());
    return pose;
}

void ActorModelCapture::endFrame() {
    // Only include local player triangles in entityOutline when a full body (3rd person) was drawn, not a 1st-person arm.
    if (captureEntities && localEntityBoneCount >= minFullBodyBones && !localEntityTriangles.empty()) {
        const size_t room = frameTriangles.size() < maxFrameTriangles ? maxFrameTriangles - frameTriangles.size() : 0;
        const size_t copyCount = std::min(room, localEntityTriangles.size());
        frameTriangles.insert(frameTriangles.end(), localEntityTriangles.begin(), localEntityTriangles.begin() + copyCount);
    }
    capturing = false;
    captureEntities = false;
    capturePlayer = false;
    captureDissolve = false;
}

uint32_t ActorModelCapture::readSkinTexture(const void* textureParams) const {
    if (!textureAbiReady || !textureParams) return 0;
    const unsigned char* primary = field<const unsigned char*>(textureParams, 0);
    if (!primary) return 0;
    const unsigned char* control = field<const unsigned char*>(primary, textureControlOffset);
    if (!control) return 0;
    const uint8_t readyFlag = __atomic_load_n(control + textureReadyFlagOffset, __ATOMIC_ACQUIRE);
    if ((readyFlag & 1U) == 0U) return 0;
    const unsigned char* resource = field<const unsigned char*>(control, textureResourceOffset);
    if (!resource) return 0;
    if (field<int32_t>(resource, textureResourceTypeOffset) != 1) return 0;
    const unsigned char* texture = resource + textureObjectOffset;
    if (field<int32_t>(texture, textureBackendTypeOffset) != 1) return 0;
    const int32_t width = field<int32_t>(texture, textureWidthOffset);
    const int32_t height = field<int32_t>(texture, textureHeightOffset);
    const uint32_t glName = field<uint32_t>(texture, textureGlNameOffset);
    const uint32_t target = field<uint32_t>(texture, textureGlTargetOffset);
    if (!glName || target != glTexture2DTarget || width <= 0 || height <= 0 ||
        width > maxTextureDimension || height > maxTextureDimension) {
        return 0;
    }
    return glName;
}

uint32_t ActorModelCapture::assignEntityId(void* actor) {
    for (size_t i = 0; i < seenActors.size(); ++i) {
        if (seenActors[i] == actor) return static_cast<uint32_t>(i + 1);
    }
    seenActors.push_back(actor);
    return static_cast<uint32_t>(seenActors.size());
}

ActorModelCapture::CapturedActor* ActorModelCapture::findOrCreateActor(void* actor, uint64_t runtimeId) {
    for (CapturedActor& existing : frameActors) {
        if (existing.actor == actor) return &existing;
    }
    if (frameActors.size() >= maxDissolveActors) return nullptr;
    frameActors.push_back({actor, runtimeId, {}, {}});
    return &frameActors.back();
}

void ActorModelCapture::onRender(void* originalFn, void* renderer, void* context, void* data) {
    const auto native = reinterpret_cast<void(*)(void*, void*, void*)>(originalFn);
    if (!capturing || !context || !data) {
        native(renderer, context, data);
        return;
    }
    void* actor = reinterpret_cast<void*(*)(void*)>(actorFromData)(data);
    uint64_t runtimeId = 0;
    if (captureDissolve && actor) {
        const std::optional<ActorComponent> runtime = actorComponent(actor, abi::PlayerFacts_runtimeHash);
        if (runtime) runtimeId = field<uint64_t>(actorComponentData(*runtime, sizeof(uint64_t)), 0);
        if (suppressActor && suppressActor(actor, runtimeId)) return;
    }
    RenderScope scope{actor, runtimeId, context, activeScope};
    activeScope = &scope;
    native(renderer, context, data);
    activeScope = scope.previous;
}

void ActorModelCapture::captureMesh(const void* mesh, const void* texture, const RenderScope& scope) {
    if (!mesh || !scope.context) return;
    if (field<uint8_t>(mesh, meshActiveOffset) == 0) return;

    void* local = localPlayer.load(std::memory_order_acquire);
    const bool isLocal = local != nullptr && scope.actor == local;
    const bool freshPoseMesh = capturePlayer && isLocal && playerPoseFaces.size() < maxPoseFaces &&
        std::find(localPoseMeshes.begin(), localPoseMeshes.end(), mesh) == localPoseMeshes.end();
    const std::pair<void*, const void*> entityKey{scope.actor, mesh};
    const bool freshEntityMesh = captureEntities &&
        (isLocal ? localEntityTriangles.size() : frameTriangles.size()) < maxFrameTriangles &&
        std::find(seenEntityMeshes.begin(), seenEntityMeshes.end(), entityKey) == seenEntityMeshes.end();
    CapturedActor* dissolveSlot = (captureDissolve && scope.actor) ? findOrCreateActor(scope.actor, scope.runtimeId) : nullptr;
    const bool collectDissolve = dissolveSlot != nullptr &&
        (dissolveSlot->triangles.size() < maxDissolveTrianglesPerActor ||
         dissolveSlot->cubes.size() < maxDissolveCubesPerActor);
    if (!freshPoseMesh && !freshEntityMesh && !collectDissolve) return;

    void* stack = reinterpret_cast<void*(*)(void*)>(worldMatrixStack)(scope.context);
    if (!stack) return;
    const float* worldMat = reinterpret_cast<const float*(*)(void*)>(matrixTop)(stack);
    if (!worldMat || !finiteMatrix(worldMat)) return;

    const unsigned char* bonesBegin = field<const unsigned char*>(mesh, meshBonesBeginOffset);
    const unsigned char* bonesEnd = field<const unsigned char*>(mesh, meshBonesEndOffset);
    const unsigned char* matsBegin = field<const unsigned char*>(mesh, meshBoneMatricesBeginOffset);
    const unsigned char* matsEnd = field<const unsigned char*>(mesh, meshBoneMatricesEndOffset);
    size_t boneCount = 0;
    size_t matrixCount = 0;
    if (!validSpan(bonesBegin, bonesEnd, sizeof(void*), boneCount) ||
        !validSpan(matsBegin, matsEnd, matrixBytes, matrixCount)) {
        return;
    }
    const size_t count = std::min({boneCount, matrixCount, maxBonesPerMesh});
    if (count == 0) return;

    if (freshPoseMesh) localPoseMeshes.push_back(mesh);
    if (freshEntityMesh) seenEntityMeshes.push_back(entityKey);
    const uint32_t skinTexture = freshEntityMesh ? readSkinTexture(texture) : 0;
    const uint32_t entityId = freshEntityMesh ? assignEntityId(scope.actor ? scope.actor : const_cast<void*>(mesh)) : 1U;
    std::vector<render::ModelTriangle>& entityOut = isLocal ? localEntityTriangles : frameTriangles;

    const void* const* bones = reinterpret_cast<const void* const*>(bonesBegin);
    const float* matrices = reinterpret_cast<const float*>(matsBegin);
    for (size_t i = 0; i < count; ++i) {
        const void* bone = bones[i];
        if (!bone) continue;
        const float* boneMat = matrices + i * 16;
        if (!activeBoneMatrix(boneMat)) continue;
        const std::array<float, 16> combined = multiplyColumnMajor(worldMat, boneMat);
        if (freshPoseMesh) {
            ++localPoseBoneCount;
            appendBoneQuads(bone, combined, playerPoseFaces, maxPoseFaces);
        }
        if (freshEntityMesh && entityOut.size() + 2 <= maxFrameTriangles) {
            if (isLocal) ++localEntityBoneCount;
            appendBoneGeometry(bone, combined, entityId, entityOut, maxFrameTriangles, nullptr, 0, skinTexture);
        }
        if (collectDissolve) {
            appendBoneGeometry(bone, combined, 1U, dissolveSlot->triangles, maxDissolveTrianglesPerActor,
                &dissolveSlot->cubes, maxDissolveCubesPerActor);
        }
    }
}

void ActorModelCapture::dataDrivenRenderHook(void* renderer, void* context, void* data) {
    ActorModelCapture& self = *instance;
    self.onRender(__atomic_load_n(&self.originalDataDriven, __ATOMIC_ACQUIRE), renderer, context, data);
}

void ActorModelCapture::mobRenderHook(void* renderer, void* context, void* data) {
    ActorModelCapture& self = *instance;
    self.onRender(__atomic_load_n(&self.originalMob, __ATOMIC_ACQUIRE), renderer, context, data);
}

void ActorModelCapture::meshSubmitHook(void* mesh, void* screen, void* parameters, void* materialContext,
                                       uint16_t value, void* material, void* texture, void* batcher,
                                       void* arg8, void* arg9, uint8_t arg10, bool arg11) {
    ActorModelCapture& self = *instance;
    if (capturing && activeScope) {
        self.captureMesh(mesh, texture, *activeScope);
    }
    const auto native = reinterpret_cast<void(*)(void*, void*, void*, void*, uint16_t, void*, void*, void*,
                                                 void*, void*, uint8_t, bool)>(
        __atomic_load_n(&self.originalSubmit, __ATOMIC_ACQUIRE));
    native(mesh, screen, parameters, materialContext, value, material, texture, batcher, arg8, arg9, arg10, arg11);
}

}
