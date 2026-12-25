#pragma once

#include "core/Json.h"
#include <chrono>
#include <mutex>
#include <optional>
#include <string>

namespace infinite {

class ToolGlow {
public:
    using Clock = std::chrono::steady_clock;
    struct Glow { float radius; float intensity; };
    static Json schema();
    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool enabled);
    void configure(const cJSON& request);
    void observe(bool heldTool, Clock::time_point now);
    std::optional<Glow> glow(Clock::time_point now) const;
    void reset(bool session);
    void fail(const Error& error);
    bool enabled() const;

private:
    struct Field { const char* key; const char* label; const char* unit; int minimum, maximum, initial; };
    static constexpr Field radius{"radiusPercent", "光晕范围", "%", 5, 60, 36};
    static constexpr Field intensity{"intensityPercent", "光晕亮度", "%", 20, 160, 110};
    static int setting(const cJSON& request, const Field& field);
    Json statusLocked(bool ready) const;

    mutable std::mutex mutex;
    bool active = false;
    bool glowing = false;
    int radiusValue = radius.initial;
    int intensityValue = intensity.initial;
    Clock::time_point updated{};
    std::string error;
};

}
