#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace infinite {

class ProjectionPrinter {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;

    enum class State : uint8_t {
        Off = 0,
        Idle = 1,
        Running = 2,
        WaitingMaterial = 3,
        WaitingSupport = 4,
        Complete = 5,
        Error = 6
    };

    struct SupportPlacement {
        std::array<int32_t, 3> supportPos;
        uint8_t face = 1;
        std::array<float, 3> click{0.5f, 1.0f, 0.5f};
    };

    struct Counters {
        uint64_t total = 0;
        uint64_t placed = 0;
        uint64_t skipped = 0;
    };

    static constexpr int minimumRate = 1;
    static constexpr int maximumRate = 20;
    static constexpr int defaultRate = 4;
    static constexpr double maximumReach = 4.5;

    static bool isPlaceable(std::string_view canonicalName);
    static bool isUnsafeSupport(std::string_view canonicalName);
    static bool intersectsPlayerAabb(const std::array<int32_t, 3>& blockPos,
        const std::array<double, 3>& playerFeet);
    static std::optional<SupportPlacement> chooseSupport(
        const std::array<int32_t, 3>& target,
        const std::array<double, 3>& eyePos,
        const std::function<bool(const std::array<int32_t, 3>&)>& validSupport);
    static const char* stateName(State state);
    static std::chrono::milliseconds stepInterval(int rate);
};

}
