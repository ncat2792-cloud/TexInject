#pragma once

#include "core/Json.h"
#include <chrono>
#include <mutex>
#include <optional>
#include <string>

namespace infinite {

class DynamicLight {
public:
    using Clock = std::chrono::steady_clock;
    struct Glow { float radius; float intensity; };

    static Json schema();
    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool enabled);
    void configure(const cJSON& request);
    void observe(bool heldLight, Clock::time_point now);
    void observeLevel(int level, Clock::time_point now);
    int scaledLevel(int baseLevel) const;
    std::optional<Glow> glow(Clock::time_point now) const;
    void reset(bool session);
    void fail(const Error& error);
    bool enabled() const;

private:
    struct Field { const char* key; const char* label; const char* unit; int minimum, maximum, initial; };
    static constexpr Field radius{"radiusPercent", "光照范围", "%", 10, 120, 55};
    static constexpr Field intensity{"intensityPercent", "亮度", "%", 20, 160, 95};
    static int setting(const cJSON& request, const Field& field);
    Json statusLocked(bool ready) const;

    mutable std::mutex mutex;
    bool active = false;
    bool holdingLight = false;
    int lightLevel = 0;
    int radiusPercent = radius.initial;
    int intensityPercent = intensity.initial;
    Clock::time_point updated{};
    std::string error;
};

}
