#pragma once

#include "core/Json.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <vector>

namespace infinite::game {

class UnderwaterCaustics {
public:
    using Clock = std::chrono::steady_clock;

    struct Frame { float phase; };

    struct FloorPatch {
        int32_t x = 0;
        int32_t z = 0;
        float bottomY = 0.0f;
        float surfaceY = 0.0f;
    };

    struct SunShaft {
        int32_t x = 0;
        int32_t z = 0;
        float surfaceY = 0.0f;
        float bottomY = 0.0f;
        float deltaX = 0.0f;
        float deltaZ = 0.0f;
        float startX = 0.5f;
        float startZ = 0.5f;
        float halfWidth = 0.11f;
    };

    struct Scene {
        uint64_t world = 0;
        float daylight = 0.5f;
        bool directSun = false;
        std::array<float, 3> sunTravel{0.0f, -1.0f, 0.0f};
        std::vector<FloorPatch> patches;
        std::vector<SunShaft> shafts;
    };

    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool enabled);
    bool enabled() const;
    void observe(uint64_t world, bool underwater, Clock::time_point now);
    void publishScan(uint64_t world, int32_t centerX, int32_t centerZ, int32_t keepRadius,
                     float daylight, bool directSun, std::array<float, 3> sunTravel,
                     const std::vector<FloorPatch>& batch);
    std::optional<Frame> frame(uint64_t world, Clock::time_point now) const;
    std::optional<Scene> scene(uint64_t world, Clock::time_point now) const;
    void reset(bool session);
    void leave();
    void failed(const Error& failure);

private:
    struct Sample {
        uint64_t world;
        bool underwater;
        Clock::time_point time;
    };

    Json statusLocked(bool ready) const;
    void clearLocked();

    static constexpr std::chrono::milliseconds sampleLifetime{500};
    mutable std::mutex mutex;
    bool active = false;
    std::optional<Sample> latest;
    float daylightValue = 0.5f;
    bool directSunValue = false;
    std::array<float, 3> sunTravelDir{0.0f, -1.0f, 0.0f};
    std::vector<FloorPatch> patches;
    std::vector<SunShaft> shafts;
    std::string error;
};

}
