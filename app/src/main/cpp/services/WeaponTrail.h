#pragma once

#include "core/Json.h"
#include "core/WorldGeometry.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace infinite {

class WeaponTrail {
public:
    using Clock = std::chrono::steady_clock;

    static Json schema();
    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool enabled);
    Json configure(bool ready, const cJSON& request);
    float glowIntensity() const;
    bool enabled() const;
    void setWeaponHeld(bool held) { holdingWeapon.store(held, std::memory_order_release); }
    bool weaponHeld() const { return holdingWeapon.load(std::memory_order_acquire); }
    void reset(bool session);
    void leave();
    void observe(uint64_t world, std::array<double, 3> point, Clock::time_point now);
    void observeSwing(uint64_t world, Clock::time_point now);
    void observeWorldSwing(uint64_t world, std::array<double, 3> origin,
        std::array<float, 3> right, std::array<float, 3> up, std::array<float, 3> forward,
        Clock::time_point now);
    void append(uint64_t world, const std::array<float, 16>& matrix, Clock::time_point now,
        std::vector<render::Primitive>& output) const;
    void appendRender(uint64_t world, const std::array<float, 3>& eye,
        const std::array<float, 3>& right, const std::array<float, 3>& up,
        const std::array<float, 3>& forward, Clock::time_point now,
        std::vector<render::Primitive>& firstPersonRibbon, std::vector<render::Primitive>& firstPersonGlow,
        std::vector<render::Primitive>& worldRibbon, std::vector<render::Primitive>& worldGlow) const;
    void failed(const Error& failure);

private:
    struct Trail {
        std::array<double, 3> point;
        Clock::time_point born;
    };

    struct SwingSlash {
        bool firstPerson = true;
        int style = 0;
        std::array<double, 3> origin{};
        std::array<double, 3> right{};
        std::array<double, 3> up{};
        std::array<double, 3> forward{};
        Clock::time_point born{};
    };

    Json statusLocked(bool ready) const;
    static std::array<double, 3> axis(const std::array<float, 16>& matrix, size_t row);
    void clearLocked();

    mutable std::mutex mutex;
    bool active = false;
    std::atomic<bool> holdingWeapon{false};
    uint32_t rgb = 0x00ffffffU;
    int glowPercent = 100;
    int lineWidthValue = 3;
    uint64_t revision = 0;
    int slashSequence = 0;
    std::deque<Trail> trails;
    std::deque<SwingSlash> slashes;
    std::string error;
};

}
