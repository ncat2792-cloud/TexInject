#pragma once

#include "core/Json.h"
#include "GlowWireframe.h"
#include "core/WorldGeometry.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace infinite {

class ContainerEsp {
public:
    using Clock = std::chrono::steady_clock;

    enum class Kind : uint8_t {
        None,
        Chest,
        EnderChest,
        Hopper,
        BrewingStand,
        DecoratedPot,
        FullBlock
    };

    struct Config {
        render::WireMode wireMode = render::WireMode::Wire3D;
        uint32_t color = 0xffffffff;
        int radius = 24;
        int lineWidth = 2;
        bool throughWalls = true;
    };

    struct Sample {
        int32_t x, y, z;
        Kind kind;
        bool hasPartner = false;
        int32_t partnerX = 0, partnerY = 0, partnerZ = 0;
    };

    struct SweepPlan {
        uint64_t world = 0;
        int32_t centerX = 0, centerY = 0, centerZ = 0;
        int32_t radius = 0;
        int32_t minX = 0, maxX = 0, minY = 0, maxY = 0, minZ = 0, maxZ = 0;
        int32_t nextX = 0, nextZ = 0;
        bool active = false;
    };

    static constexpr int minRadius = 8;
    static constexpr int maxRadius = 32;
    static constexpr int minLineWidth = 1;
    static constexpr int maxLineWidth = 5;
    static constexpr size_t maxContainers = 512;

    static Kind classify(std::string_view name);
    static Json schema();

    bool enabled() const;
    Config config() const;
    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool value);
    Json configure(const cJSON& request, bool ready);
    void restoreSettings(const cJSON& values);

    bool prepareSweep(uint64_t world, int32_t centerX, int32_t centerY, int32_t centerZ,
                      int32_t worldMinY, int32_t worldMaxY, Clock::time_point now);
    SweepPlan currentSweep() const;
    void advanceSweep(uint64_t world, int32_t nextX, int32_t nextZ,
                      std::vector<Sample>&& found, bool completed, Clock::time_point now);
    void append(uint64_t world, const std::array<float, 3>& cameraEye, Clock::time_point now,
                std::vector<render::Primitive>& output, bool& depthTest) const;
    void failed(const Error& failure);
    void reset(bool session);

private:
    static uint32_t parseHexColor(std::string_view raw);
    static std::string formatHexColor(uint32_t argb);
    static void validate(const Config& candidate);
    Json statusLocked(bool ready) const;
    void buildTopologyLocked();
    void clearTopologyLocked();

    static constexpr int32_t moveRescanThreshold = 4;
    static constexpr std::chrono::milliseconds refreshInterval{500};
    static constexpr std::chrono::milliseconds sampleLifetime{2500};

    mutable std::mutex mutex;
    bool active = false;
    std::string error;
    Config settings;
    uint64_t configRevision = 1;
    uint64_t sweepConfigRevision = 0;
    SweepPlan sweep;
    std::vector<Sample> staging;
    uint64_t committedWorld = 0;
    int32_t committedCenterX = 0, committedCenterY = 0, committedCenterZ = 0;
    Clock::time_point lastSweepDone{};
    Clock::time_point lastActivity{};
    std::vector<render::Box> standaloneBoxes;
    std::vector<render::VoxelCluster> clusters;
    size_t committedContainerCount = 0;
};

}
