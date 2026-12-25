#pragma once

#include "core/Json.h"
#include "GlowWireframe.h"
#include "core/WorldGeometry.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string_view>
#include <vector>

namespace infinite {

class OreOutline {
public:
    using Clock = std::chrono::steady_clock;

    enum class Mode : uint8_t { Transparent, Outline, Hybrid };
    enum class Kind : uint8_t {
        None,
        AncientDebris,
        Diamond,
        Emerald,
        Gold,
        Amethyst,
        Redstone,
        Lapis,
        Iron,
        Quartz,
        Copper,
        Coal
    };

    struct Config {
        Mode mode = Mode::Transparent;
        render::WireMode wireMode = render::WireMode::Wire3D;
        int radius = 18;
        int lineWidth = 2;
        bool throughWalls = true;
        bool showCommonOres = true;
    };

    struct Block {
        int32_t x, y, z;
        Kind kind;
    };

    struct OreCluster {
        Kind kind;
        render::VoxelCluster cluster;
    };

    struct SweepPlan {
        uint64_t world = 0;
        int32_t centerX = 0, centerY = 0, centerZ = 0;
        int32_t radius = 0;
        int32_t minX = 0, maxX = 0, minY = 0, maxY = 0, minZ = 0, maxZ = 0;
        int32_t nextX = 0, nextZ = 0;
        bool showCommon = true;
        bool active = false;
    };

    static constexpr int minRadius = 8;
    static constexpr int maxRadius = 32;
    static constexpr int minLineWidth = 1;
    static constexpr int maxLineWidth = 5;
    static constexpr size_t maxBlocks = 384;

    static Kind classify(std::string_view name);
    static bool common(Kind kind);
    static uint32_t color(Kind kind);
    static const char* modeName(Mode mode);
    static std::optional<Mode> parseMode(std::string_view name);
    static Json schema();

    Config config() const;
    Mode mode() const;
    bool usesTransparent() const;
    bool usesOutline() const;
    bool throughWalls() const;
    bool showCommonOres() const;

    void configure(const cJSON& request);
    void restoreSettings(const cJSON& values);
    void appendStatus(cJSON& target) const;

    bool prepareSweep(uint64_t world, int32_t centerX, int32_t centerY, int32_t centerZ,
                      int32_t worldMinY, int32_t worldMaxY, Clock::time_point now);
    SweepPlan currentSweep() const;
    void advanceSweep(uint64_t world, int32_t nextX, int32_t nextZ,
                      std::vector<Block>&& found, bool completed, Clock::time_point now);
    void append(uint64_t world, const std::array<float, 3>& cameraEye, Clock::time_point now,
                std::vector<render::Primitive>& output, bool& depthTest) const;
    void clear();

private:
    static uint8_t priority(Kind kind);
    static void validate(const Config& candidate);
    void clearLocked();

    static constexpr int32_t moveRescanThreshold = 4;
    static constexpr std::chrono::milliseconds refreshInterval{350};
    static constexpr std::chrono::milliseconds sampleLifetime{2500};

    mutable std::mutex mutex;
    Config settings;
    uint64_t configRevision = 1;
    uint64_t sweepConfigRevision = 0;
    SweepPlan sweep;
    std::vector<Block> staging;
    uint64_t committedWorld = 0;
    int32_t committedCenterX = 0, committedCenterY = 0, committedCenterZ = 0;
    Clock::time_point lastSweepDone{};
    Clock::time_point lastActivity{};
    std::vector<Block> committed;
    std::vector<OreCluster> committedClusters;
};

}
