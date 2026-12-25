#pragma once

#include "core/Json.h"
#include <array>
#include <chrono>
#include <mutex>
#include <optional>
#include <string>

namespace infinite {

class FreeCam {
public:
    using Clock = std::chrono::steady_clock;
    struct ManualInput {
        float forward = 0.0f;
        float right = 0.0f;
        float up = 0.0f;
    };
    static Json schema();
    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool enabled);
    void configure(const cJSON& request);
    void setManualInput(float forward, float right, float up, Clock::time_point now);
    ManualInput manualInput(Clock::time_point now) const;
    void clearManualInput();
    void observe(uint64_t world, std::array<float, 3> eye, std::array<float, 3> right,
        std::array<float, 3> forward, float strafe, float advance, bool sprint, Clock::time_point now,
        float vertical = 0.0f);
    std::optional<std::array<float, 3>> position(uint64_t world, Clock::time_point now = Clock::now()) const;
    void reset(bool session);
    void fail(const Error& error);
    bool active() const;

private:
    struct Field { const char* key; const char* label; const char* unit; int minimum, maximum, initial; };
    static constexpr Field speed{"speed", "飞行速度", "格/秒", 2, 64, 12};
    static constexpr Field sprint{"sprintPercent", "疾跑倍率", "%", 100, 300, 180};
    static constexpr Field smoothing{"smoothingMs", "响应时间", "毫秒", 20, 300, 80};
    static int setting(const cJSON& request, const Field& field);
    Json statusLocked(bool ready) const;
    void clearLocked(uint64_t world);

    mutable std::mutex mutex;
    bool enabled = false;
    int speedValue = speed.initial;
    int sprintPercent = sprint.initial;
    int smoothingMs = smoothing.initial;
    uint64_t revision = 0;
    bool hasPosition = false;
    std::array<float, 3> eye{};
    std::array<float, 3> velocity{};
    Clock::time_point updated{};
    ManualInput manual{};
    Clock::time_point manualUpdated{};
    std::string error;
};

}
