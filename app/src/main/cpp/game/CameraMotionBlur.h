#pragma once

#include "CameraSnapshot.h"
#include <chrono>
#include <mutex>
#include <optional>

namespace infinite::game {

class CameraMotionBlur {
public:
    using Clock = std::chrono::steady_clock;

    CameraMotionBlur();

    struct Blur {
        float directionX;
        float directionY;
        float radiusPixels;
    };

    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool enabled);
    Json configure(bool ready, const cJSON& arguments);
    static Json schema();
    bool enabled() const;
    std::optional<Blur> sample(uint64_t world, const CameraSnapshot::View& view, Clock::time_point now);
    void reset(bool session);
    void failed(const Error& failure);

private:
    struct Settings {
        int pixelsPerRadianPerSecond;
        int maximumBlurPixels;
        int minimumAngularVelocity;
    };

    struct Previous {
        uint64_t world;
        std::array<float, 3> right;
        std::array<float, 3> up;
        std::array<float, 3> forward;
        Clock::time_point time;
    };

    Json statusLocked(bool ready) const;
    void clearLocked();

    mutable std::mutex mutex;
    bool active = false;
    Settings settings;
    std::optional<Previous> previous;
    std::string error;
};

}
