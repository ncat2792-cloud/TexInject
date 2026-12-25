#pragma once

#include "FeatureRegistry.h"
#include "core/WorldGeometry.h"
#include <chrono>
#include <mutex>
#include <optional>
#include <vector>

namespace infinite::game {

class SubtleEffects {
public:
    using Clock = std::chrono::steady_clock;
    struct Locomotion { bool onGround, sprinting, gliding; };
    static Feature descriptor();
    static Json schema();
    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool enabled);
    Json configure(const cJSON& request);
    bool enabled() const;
    void reset(bool session);
    void leave();
    void observe(uint64_t world, const void* player, std::array<double, 3> position,
        Locomotion locomotion, std::optional<float> temperature,
        const cJSON& effects, Clock::time_point now);
    void impact(uint64_t world, std::array<double, 3> point, Clock::time_point now);
    void append(uint64_t world, const std::array<float, 16>& matrix, Clock::time_point now,
        std::vector<render::Primitive>& output) const;
    void failed(const Error& failure);

private:
    struct Settings {
        int density = 3;
        int sizePercent = 100;
        int lifetimeMs = 900;
    };
    struct Particle {
        std::array<double, 3> position;
        Clock::time_point born;
        std::chrono::milliseconds lifetime;
        std::array<double, 3> velocity;
        float size;
        uint32_t color;
    };

    static int setting(const cJSON& request, const char* key, int minimum, int maximum);
    Json statusLocked(bool ready) const;
    static std::array<double, 3> axis(const std::array<float, 16>& matrix, size_t row);
    void appendParticleLocked(Particle particle);
    void clearLocked();

    mutable std::mutex mutex;
    bool active = false;
    Settings settings;
    uint64_t revision = 0;
    const void* player = nullptr;
    uint32_t seed = 1;
    Clock::time_point lastSpawn{}, lastDust{}, lastAirflow{}, lastHeat{};
    std::array<double, 3> previousPosition{};
    bool sampled = false;
    std::vector<Particle> particles;
    std::string error;
};

}
