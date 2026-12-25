#pragma once

#include "core/Json.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <vector>

namespace infinite::game {

class WeatherEnhancement {
public:
    using Clock = std::chrono::steady_clock;

    enum class Kind : uint8_t { Clear = 0, Rain = 1, Snow = 2 };

    struct Frame {
        float rain;
        float lightning;
        float phase;
    };

    struct SurfaceCell {
        int32_t x = 0;
        int32_t z = 0;
        float topY = 0.0f;
        bool water = false;
        uint8_t neighbours = 0;
    };

    struct Scene {
        uint64_t world = 0;
        Kind kind = Kind::Clear;
        float intensity = 0.0f;
        float wetness = 0.0f;
        bool underwater = false;
        std::vector<SurfaceCell> surfaces;
    };

    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool enabled);
    bool enabled() const;
    void observe(uint64_t world, float rain, float lightning, Clock::time_point now);
    void observeEnvironment(Kind kind, bool underwater);
    void publishSurfaces(uint64_t world, int32_t centerX, int32_t centerZ, int32_t keepRadius,
                         const std::vector<SurfaceCell>& batch);
    std::optional<Frame> frame(uint64_t world, Clock::time_point now) const;
    std::optional<Scene> scene(uint64_t world, Clock::time_point now) const;
    float wetness() const;
    void reset(bool session);
    void leave();
    void failed(const Error& failure);

private:
    struct Sample {
        uint64_t world;
        float rain;
        float lightning;
        Clock::time_point time;
    };

    Json statusLocked(bool ready) const;
    void clearLocked();

    static constexpr std::chrono::milliseconds sampleLifetime{500};
    mutable std::mutex mutex;
    bool active = false;
    std::optional<Sample> latest;
    float wetnessValue = 0.0f;
    Kind weatherKind = Kind::Clear;
    bool isUnderwater = false;
    Clock::time_point lastWetnessUpdate{};
    std::vector<SurfaceCell> surfaceCache;
    std::string error;
};

}
