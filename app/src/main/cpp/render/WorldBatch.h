#pragma once

#include "core/WorldGeometry.h"
#include "building/ChunkedProjection.h"
#include "game/CameraSnapshot.h"
#include "game/WeatherEnhancement.h"
#include "game/UnderwaterCaustics.h"
#include "services/ChunkGrid.h"
#include "services/PlayerRender.h"
#include <cstddef>
#include <optional>
#include <unordered_map>
#include <vector>

namespace infinite::render {

// Owned by the world draw callback. GPU names belong to the active EGL context.
class WorldBatch {
public:
    using Viewport = std::array<int, 4>;
    static std::optional<Viewport> viewport();
    static bool overlayTargetReady();
    static std::array<int, 2> surface(const Viewport& viewport);
    void draw(const game::CameraSnapshot::View& camera, const ChunkGrid::Frame& grid, const Viewport& viewport);
    void drawGeometry(const game::CameraSnapshot::View& camera, const std::vector<Primitive>& primitives,
                      const Viewport& viewport, bool depthTest = true, bool additive = false);
    void drawGlowGeometry(const game::CameraSnapshot::View& camera, const std::vector<Primitive>& primitives,
                          const Viewport& viewport, bool depthTest = true, float glowIntensity = 1.0f);
    void drawModelOutline(const game::CameraSnapshot::View& camera, const std::vector<ModelTriangle>& triangles,
                          const Viewport& viewport, uint32_t color, float lineWidth, bool depthTest = true,
                          float glowIntensity = 1.0f);
    void drawPlayerEffects(const game::CameraSnapshot::View& camera, const PlayerRender::RenderFrame& frame,
                           PlayerRender::Clock::time_point now, const Viewport& viewport);
    bool beginToolCapture(const Viewport& viewport);
    void endToolOutline(const Viewport& viewport, uint32_t color, float lineWidth, float glowIntensity);
    void captureDissolveHistory(const Viewport& viewport);
    void captureDissolveTile(size_t slot, const std::array<float, 4>& uvRect);
    void drawDissolveMeshes(const game::CameraSnapshot::View& camera,
                            const std::vector<DissolveVertex>& vertices, const Viewport& viewport);
    void drawProjectionChunks(const game::CameraSnapshot::View& camera,
                              building::ChunkedProjection& projection,
                              building::Document::Position origin,
                              const building::ProjectionSettings& settings,
                              uint64_t renderId,
                              const ProjectionTexturePack* textures,
                              const Viewport& viewport);
    void clearProjectionChunks();
    void drawCameraMotionBlur(const Viewport& viewport, float directionX, float directionY, float radiusPixels);
    void drawWeatherScene(const game::CameraSnapshot::View& camera, const game::WeatherEnhancement::Scene& scene,
                          int64_t nowMs, float puddleScale, float rippleScale);
    void drawUnderwaterScene(const game::CameraSnapshot::View& camera, const game::UnderwaterCaustics::Scene& scene,
                             int64_t nowMs);
    void drawNightSky(const game::CameraSnapshot::View& camera, uint64_t world, float brightness, int64_t nowMs);

private:
    struct Instance {
        std::array<float, 3> first, second, third;
        std::array<float, 4> color;
        float width;
        int triangle;
    };
    struct Stream {
        unsigned array = 0, buffer = 0;
    };
    struct ProjectionChunkGpu {
        unsigned solidVbo = 0, cutoutVbo = 0, mismatchVbo = 0, outlineVbo = 0;
        uint32_t solidCount = 0, cutoutCount = 0, mismatchCount = 0, outlineCount = 0;
        uint32_t builtMatchVersion = UINT32_MAX;
        uint64_t builtStyleKey = 0;
        uint64_t builtTextureVersion = UINT64_MAX;
        bool built = false;
    };
    struct GeometryUniforms {
        int transform = -1, viewport = -1, origin = -1, depthBias = -1;
    };
    struct SurfaceUniforms {
        int transform = -1, viewport = -1, origin = -1, depth = -1, scene = -1;
    };
    struct ProjectionUniforms {
        int transform = -1, chunkOffset = -1, blockTextures = -1, textureReady = -1, opacity = -1;
    };
    struct OutlineUniforms {
        int transform = -1, chunkOffset = -1, alphaScale = -1;
    };
    void selectContext();
    void initializeStream(Stream& stream);
    void initializeGrid();
    void drawInstances(const game::CameraSnapshot::View& camera, const Viewport& viewport,
                       const std::array<float, 3>& origin, float depthBias, size_t count, bool depthTest = true);
    static unsigned queryDepthFormat(unsigned source);
    void copyDepth(const Viewport& bounds, unsigned source);
    void ensureGlowTarget(int targetWidth, int targetHeight);
    void ensureOutlineTargets(int targetWidth, int targetHeight);
    void ensureToolTargets(int targetWidth, int targetHeight, unsigned depthInternalFormat);
    void ensureDissolveTargets();
    void ensureProjectionTargets();
    void uploadProjectionTexturePack(const ProjectionTexturePack& pack);
    void compositeOutlineFromMask(const Viewport& viewport, unsigned targetFbo, uint32_t color,
                                  float lineWidth, float glowIntensity);
    void capturePostprocess(const Viewport& bounds, unsigned source);
    void* context = nullptr;
    unsigned geometryProgram = 0, glowProgram = 0, glowCompositeProgram = 0, glowArray = 0;
    unsigned outlineMaskProgram = 0, outlineHorizProgram = 0, outlineCompositeProgram = 0;
    unsigned outlineMaskArray = 0, outlineMaskBuffer = 0, outlineFullArray = 0, outlineSkinSampler = 0;
    unsigned toolMaskProgram = 0;
    unsigned toolBeforeColorTex = 0, toolBeforeColorFbo = 0;
    unsigned toolBeforeDepthTex = 0, toolBeforeDepthFbo = 0;
    unsigned toolDepthFormat = 0;
    unsigned dissolveMeshProgram = 0, dissolveArray = 0, dissolveBuffer = 0;
    unsigned dissolvePrevTex = 0, dissolvePrevFbo = 0;
    unsigned dissolveAtlasTex = 0, dissolveAtlasFbo = 0;
    bool dissolveHistoryReady = false;
    unsigned projectionSolidProgram = 0, projectionSolidDepthProgram = 0;
    unsigned projectionCutoutProgram = 0, projectionCutoutDepthProgram = 0;
    unsigned projectionOutlineProgram = 0;
    unsigned projectionArray = 0, projectionOutlineArray = 0, projectionTexture = 0;
    GeometryUniforms geomU{};
    SurfaceUniforms surfU{};
    ProjectionUniforms projSolidU{}, projSolidDepthU{}, projCutoutU{}, projCutoutDepthU{};
    OutlineUniforms projOutlineU{};
    uint64_t projectionTextureVersion = 0, projectionRenderId = 0;
    int projectionTileSize = 0, projectionLayerCount = 0;
    std::unordered_map<uint32_t, ProjectionChunkGpu> projectionChunks;
    ProjectionChunkMesh projectionScratch;
    unsigned surfaceProgram = 0, skyProgram = 0, blurProgram = 0;
    unsigned skyArray = 0, skyBuffer = 0;
    unsigned playerEffectsProgram = 0, playerEffectsArray = 0, playerEffectsBuffer = 0;
    unsigned weatherProgram = 0, weatherArray = 0, weatherBuffer = 0;
    unsigned blurArray = 0, causticsProgram = 0, causticsArray = 0, causticsBuffer = 0;
    Stream gridStream, scriptStream;
    std::vector<Instance> instances;
    unsigned depthTexture = 0, depthTarget = 0, format = 0, blurTexture = 0, blurTarget = 0;
    unsigned glowTexture = 0, glowTarget = 0;
    unsigned outlineMaskTex = 0, outlineMaskDepth = 0, outlineMaskFbo = 0;
    unsigned outlineHorizTex = 0, outlineHorizFbo = 0;
    int width = 0, height = 0, blurWidth = 0, blurHeight = 0, glowWidth = 0, glowHeight = 0;
    int outlineWidth = 0, outlineHeight = 0, toolWidth = 0, toolHeight = 0;
};

}
