#pragma once

#include "FeatureRegistry.h"
#include "core/WorldGeometry.h"
#include <array>
#include <chrono>
#include <mutex>
#include <vector>

namespace infinite::game {

class HitEffect {
public:
    using Clock = std::chrono::steady_clock;
    static Feature descriptor();
    static Json schema();
    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool enabled);
    Json configure(bool ready, const cJSON& request);
    float glowIntensity() const;
    bool enabled() const;
    void reset(bool session);
    void observe(uint64_t world, std::array<double, 3> point, Clock::time_point now);
    void append(uint64_t world, std::array<float, 3> eye, Clock::time_point now,
                std::vector<render::Primitive>& output) const;
    void failed(const Error& failure);

private:
    struct Strike {
        uint64_t world = 0;
        Clock::time_point born{};
        std::array<double, 3> point{};
    };
    Json statusLocked(bool ready) const;
    void clearLocked();
    mutable std::mutex mutex;
    bool active = false;
    uint32_t rgb = 0x00ffffffU;
    int glowPercent = 100;
    int lineWidthValue = 3;
    std::array<Strike, 16> strikes{};
    size_t nextSlot = 0;
    std::string error;
};

}
