#pragma once

#include "FeatureRegistry.h"
#include "services/Trajectory.h"
#include <atomic>
#include <chrono>
#include <mutex>

namespace infinite::game {

class Signatures;
class PlayerEnvironment;

class TrajectoryFeature {
public:
    static Feature descriptor();
    void install(Signatures& signatures);

private:
    using Clock = std::chrono::steady_clock;
    struct Style {
        static constexpr uint32_t defaultColor = 0xffffff;
        static constexpr int defaultScale = 100;
        uint32_t color = defaultColor;
        int glow = defaultScale;
        int width = defaultScale;
        int marker = defaultScale;
    };
    struct Sample {
        uint64_t world;
        uint32_t actor;
        int slot;
        int32_t stack;
        int maximumUseTicks;
        std::optional<int> useTicks;
        std::optional<trajectory::Flight> flight;
        trajectory::Kind kind;
        trajectory::Path path;
        Clock::time_point time;
    };
    struct Position {
        uint64_t world;
        uint32_t actor;
        trajectory::Point point;
        Clock::time_point time;
    };

    static bool ready(const Startup& game);
    static Json schema();
    void tick(Startup& startup, void* game);
    void sample(Startup& startup, void* player, void* client, uint64_t world, Clock::time_point now);
    trajectory::Path predict(PlayerEnvironment& environment, void* player, void* client,
        const trajectory::Flight& flight, Clock::time_point now);
    void draw(Startup& startup, const FeatureRender& frame);
    void reset(FeatureReset reason);
    void toggle(Startup& startup);
    void configure(const cJSON& request);
    Json status(bool ready) const;
    Json scriptSample(const Startup& startup, bool launchState) const;
    static void writeLaunch(cJSON& result, const Sample& sample);
    static void writePath(cJSON& result, const Sample& sample, const std::string& revision);

    std::atomic<bool> installed{false}, enabled{false};
    uintptr_t bowSpawn = 0, cameraState = 0;
    mutable std::mutex mutex;
    std::optional<Position> previous;
    std::array<std::optional<Sample>, 4> samples;
    Style style;
};

}
