#pragma once

#include "core/Json.h"
#include "core/WorldGeometry.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace infinite {

class DeathDissolve {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr uint32_t actorEventPacket = 0x1b;
    static constexpr uint8_t deathAnimationEvent = 3;
    static constexpr size_t atlasSlots = 8;

    struct ActorSample {
        uint64_t key;
        std::array<double, 3> position;
        double height;
        int32_t health;
        int32_t maximumHealth;
        uint64_t runtimeId = 0;
        double width = 0.6;
    };

    struct FrameActorModel {
        void* actor = nullptr;
        uint64_t runtimeId = 0;
        std::span<const render::ModelTriangle> triangles;
        std::span<const render::ModelCube> cubes;
    };

    struct AtlasCapture {
        size_t slot = 0;
        std::array<float, 4> uvRect{}; // [minU, minV, maxU, maxV] in 0..1 of prev scene color
    };

    static Json schema();
    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool enabled);
    Json configure(bool ready, const cJSON& request);
    bool enabled() const;
    float glowScale() const;
    void reset(bool session);
    void leave();

    bool shouldSuppress(void* actor, uint64_t runtimeId, Clock::time_point now = Clock::now()) const;
    void cacheFrameModels(uint64_t world, std::span<const FrameActorModel> models,
        const std::array<float, 3>& eye, const std::array<float, 16>& viewProj,
        Clock::time_point now = Clock::now());
    std::vector<AtlasCapture> drainAtlasCaptures();
    void receiveActorEvent(uint64_t world, std::string_view body, Clock::time_point now = Clock::now());
    void observe(uint64_t world, std::span<const ActorSample> actors, Clock::time_point now);
    void appendMeshes(uint64_t world, const std::array<float, 3>& eye, Clock::time_point now,
        std::vector<render::DissolveVertex>& output) const;
    void failed(const Error& failure);

private:
    struct FrozenTriangle {
        std::array<float, 3> a, b, c;
        std::array<float, 3> normal;
        std::array<float, 2> uvA, uvB, uvC;
    };

    struct VoxelBlock {
        std::array<float, 3> center;
        std::array<float, 3> halfSize;
        std::array<float, 3> axisU, axisV, axisW;
        std::array<float, 2> uv;
        std::array<float, 3> velocity;
        std::array<float, 3> spinRate;
        float detachDelay;
        float flightDuration;
        float swirlPhase;
        float swirlAmp;
    };

    struct Burst {
        uint64_t runtimeId = 0;
        void* actor = nullptr;
        Clock::time_point born{};
        bool hasAtlas = false;
        size_t atlasSlot = 0;
        std::vector<FrozenTriangle> frozen;
        std::vector<VoxelBlock> blocks;
    };

    struct CachedActor {
        std::array<double, 3> feet;
        double width;
        double height;
        Clock::time_point seen;
    };

    struct CachedModel {
        void* actor = nullptr;
        uint64_t frameId = 0;
        std::array<float, 3> captureEye{};
        std::array<float, 16> captureMatrix{};
        std::vector<render::ModelTriangle> triangles;
        std::vector<render::ModelCube> cubes;
        Clock::time_point seen{};
    };

    Json statusLocked(bool ready) const;
    void spawnFromModelLocked(uint64_t world, uint64_t seedKey, uint64_t runtimeId,
        const CachedModel& model, Clock::time_point now);
    void spawnFallbackLocked(uint64_t world, uint64_t seedKey, uint64_t runtimeId,
        const std::array<double, 3>& feet, double width, double height, Clock::time_point now);
    void recordFreshDeathLocked(uint64_t world, uint64_t seedKey, uint64_t runtimeId,
        const std::array<double, 3>& feet, double width, double height, Clock::time_point now);
    void clearLocked();

    mutable std::mutex mutex;
    bool active = false;
    uint32_t rgb = 0x00ffffffU;
    int glowPercent = 100;
    uint64_t revision = 0;
    uint64_t historyFrameId = 0;
    size_t nextAtlasSlot = 0;
    std::unordered_map<uint64_t, int32_t> health;
    std::unordered_map<uint64_t, CachedActor> cachedActors;
    std::unordered_map<uint64_t, CachedModel> cachedModels;
    std::unordered_map<uint64_t, Clock::time_point> pendingDeaths;
    std::unordered_map<uint64_t, Clock::time_point> recentDeaths;
    std::unordered_map<void*, Clock::time_point> suppressedActors;
    std::vector<AtlasCapture> pendingCaptures;
    std::deque<Burst> bursts;
    std::string error;
};

}
