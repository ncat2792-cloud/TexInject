#pragma once

#include "core/Json.h"
#include <array>
#include <chrono>
#include <mutex>
#include <optional>
#include <string>

namespace infinite {

class BarrelRoll {
public:
    using Clock = std::chrono::steady_clock;
    static Json schema();
    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool enabled);
    void configure(const cJSON& request);
    void observeFlight(uint64_t world, bool gliding, bool submerged, double x, double z,
        double yawRadians, Clock::time_point now);
    std::optional<float> angle(uint64_t world, Clock::time_point now) const;
    float presentRoll(uint64_t world, Clock::time_point now);
    void reset(bool session);
    void fail(const Error& error);
    bool active() const;

private:
    struct Field { const char* key; const char* label; const char* unit; int minimum, maximum, initial; };
    struct Settings {
        int bankingStrength;
        int rightingStrength;
        int sensitivityPercent;
        int smoothingMs;
        bool submergedDisable;
    };
    static constexpr Field banking{"bankingStrength", "倾斜幅度", "度", 0, 45, 20};
    static constexpr Field righting{"rightingStrength", "回正力度", "%", 10, 100, 50};
    static constexpr Field sensitivity{"sensitivityPercent", "转向灵敏度", "%", 25, 300, 100};
    static constexpr Field smoothing{"smoothingMs", "响应时间", "毫秒", 20, 500, 120};
    static int setting(const cJSON& request, const Field& field);
    Json statusLocked(bool ready) const;
    void clearLocked(uint64_t world);

    struct Spring {
        float roll = 0.0f;
        float velocity = 0.0f;
        float returnTime = 0.0f;
        uint64_t world = 0;
        bool hasTime = false;
        Clock::time_point lastTime{};
    };
    mutable std::mutex mutex;
    bool enabled = false;
    Settings settings{banking.initial, righting.initial, sensitivity.initial, smoothing.initial, true};
    uint64_t revision = 0;
    bool hasPosition = false;
    bool hasVelocity = false;
    bool flightActive = false;
    double lastX = 0;
    double lastZ = 0;
    double velX = 0;
    double velZ = 0;
    double rollDegrees = 0;
    Spring spring{};
    Clock::time_point updated{};
    Clock::time_point lastMoveTime{};
    std::string error;
};

}
