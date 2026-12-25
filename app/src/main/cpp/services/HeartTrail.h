#pragma once

#include "core/Json.h"
#include "core/WorldGeometry.h"
#include <atomic>
#include <chrono>
#include <mutex>
#include <vector>

namespace infinite {

class HeartTrail {
public:
    using Clock = std::chrono::steady_clock;
    bool enabled() const { return active.load(); }
    void setEnabled(bool enabled);
    void leave();
    Json status(bool ready) const;
    static Json schema();
    void configure(const cJSON& request);
    void observe(uint64_t world, const void* player, std::array<double, 3> feet, Clock::time_point now);
    void append(uint64_t world, const std::array<float, 16>& matrix, Clock::time_point now,
                std::vector<render::Primitive>& output) const;
    void failed(const Error& failure);

private:
    struct Field { const char* key; const char* label; const char* unit; int minimum, maximum, initial; };
    static constexpr Field interval{"intervalMs", "间隔", "毫秒", 50, 1000, 50};
    static constexpr Field lifetime{"lifetimeMs", "寿命", "毫秒", 200, 3000, 1800};
    static constexpr Field size{"sizePercent", "大小", "%", 30, 250, 100};
    static constexpr Field rise{"risePercent", "上升速度", "%", 0, 250, 100};
    static int setting(const cJSON& request, const Field& field);
    struct Settings {
        std::chrono::milliseconds interval{HeartTrail::interval.initial}, lifetime{HeartTrail::lifetime.initial};
        int sizePercent = size.initial, risePercent = rise.initial;
    };
    struct Particle {
        std::array<double, 3> position;
        Clock::time_point born;
        std::chrono::milliseconds lifetime;
        float size, rise;
    };

    std::atomic<bool> active{false};
    mutable std::mutex mutex;
    Settings settings;
    std::vector<Particle> particles;
    uint64_t revision = 0;
    const void* actor = nullptr;
    uint32_t seed = 1;
    std::string error;
};

}
