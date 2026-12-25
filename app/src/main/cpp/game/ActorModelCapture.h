#pragma once

#include "HookManager.h"
#include "Signatures.h"
#include "core/WorldGeometry.h"
#include "services/PlayerRender.h"
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace infinite::game {

// Captures posed 3D actor model triangles synchronously within a single LevelRenderer world pass.
class ActorModelCapture {
public:
    static constexpr size_t maxFrameTriangles = 65536;
    static constexpr size_t maxBonesPerMesh = 256;
    static constexpr size_t maxDissolveActors = 32;
    static constexpr size_t maxDissolveTrianglesPerActor = 512;
    static constexpr size_t maxDissolveCubesPerActor = 64;

    struct CapturedActor {
        void* actor = nullptr;
        uint64_t runtimeId = 0;
        std::vector<render::ModelTriangle> triangles;
        std::vector<render::ModelCube> cubes;
    };

    void install(Signatures& signatures, HookManager& hooks);
    bool ready() const { return installed.load(std::memory_order_acquire); }

    void setLocalPlayer(void* player) { localPlayer.store(player, std::memory_order_release); }
    void beginFrame(bool captureEntities, bool capturePlayer, bool captureDissolve = false);
    void endFrame();
    const std::vector<render::ModelTriangle>& triangles() const { return frameTriangles; }
    std::shared_ptr<PlayerRender::FrozenPose> takeLocalPose(std::array<float, 3> eye);
    const std::vector<CapturedActor>& actorMeshes() const { return frameActors; }
    size_t entityCount() const { return seenActors.size(); }

    std::function<bool(void* actor, uint64_t runtimeId)> suppressActor;

    static std::array<float, 16> multiplyColumnMajor(const float* left, const float* right);
    static bool activeBoneMatrix(const float* matrix);
    static void appendBoneGeometry(const void* bone, const std::array<float, 16>& matrix,
                                   uint32_t entityId, std::vector<render::ModelTriangle>& output,
                                   size_t limit = maxFrameTriangles,
                                   std::vector<render::ModelCube>* cubesOut = nullptr,
                                   size_t cubeLimit = maxDissolveCubesPerActor,
                                   uint32_t skinTexture = 0);

private:
    struct RenderScope {
        void* actor;
        uint64_t runtimeId;
        void* context;
        RenderScope* previous;
    };

    static void dataDrivenRenderHook(void* renderer, void* context, void* data);
    static void mobRenderHook(void* renderer, void* context, void* data);
    static void meshSubmitHook(void* mesh, void* screen, void* parameters, void* materialContext,
                               uint16_t value, void* material, void* texture, void* batcher,
                               void* arg8, void* arg9, uint8_t arg10, bool arg11);

    void onRender(void* originalFn, void* renderer, void* context, void* data);
    void captureMesh(const void* mesh, const void* texture, const RenderScope& scope);
    uint32_t readSkinTexture(const void* textureParams) const;
    uint32_t assignEntityId(void* actor);
    CapturedActor* findOrCreateActor(void* actor, uint64_t runtimeId);

    static ActorModelCapture* instance;
    static thread_local bool capturing;
    static thread_local bool captureEntities;
    static thread_local bool capturePlayer;
    static thread_local bool captureDissolve;
    static thread_local RenderScope* activeScope;

    std::atomic<bool> installed{false};
    std::atomic<void*> localPlayer{nullptr};
    bool textureAbiReady = false;
    void* originalDataDriven = nullptr;
    void* originalMob = nullptr;
    void* originalSubmit = nullptr;
    uintptr_t actorFromData = 0;
    uintptr_t worldMatrixStack = 0;
    uintptr_t matrixTop = 0;

    std::vector<void*> seenActors;
    std::vector<std::pair<void*, const void*>> seenEntityMeshes;
    std::vector<const void*> localPoseMeshes;
    size_t localPoseBoneCount = 0;
    size_t localEntityBoneCount = 0;
    std::vector<render::ModelTriangle> frameTriangles;
    std::vector<render::ModelTriangle> localEntityTriangles;
    std::vector<std::array<std::array<float, 3>, 4>> playerPoseFaces;
    std::vector<CapturedActor> frameActors;
};

}
