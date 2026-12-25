#pragma once

#include "core/WorldGeometry.h"
#include "core/Json.h"
#include <chrono>
#include <deque>
#include <mutex>

namespace infinite::game {

class MovementTrail {
public:
    using Clock = std::chrono::steady_clock;

    static Json schema();
    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool enabled);
    Json configure(bool ready, const cJSON& request);
    float glowIntensity() const;
    bool enabled() const;
    void reset(bool session);
    void leave();
    void observe(uint64_t world, uint64_t actorLife, std::array<double, 3> position, Clock::time_point now);
    void append(uint64_t world, Clock::time_point now, std::vector<render::Primitive>& output) const;
    void failed(const Error& failure);

private:
    struct Sample {
        std::array<double, 3> position;
        Clock::time_point time;
    };

    Json statusLocked(bool ready) const;
    void clearLocked();

    static constexpr std::chrono::milliseconds sampleInterval{50};
    static constexpr std::chrono::milliseconds lifetime{1400};
    mutable std::mutex mutex;
    bool active = false;
    uint32_t rgb = 0x00ffffffU;
    int glowPercent = 100;
    int lineWidthValue = 2;
    uint64_t revision = 0;
    uint64_t actorLife = 0;
    std::deque<Sample> samples;
    std::string error;
};

}
