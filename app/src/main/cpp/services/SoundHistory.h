#pragma once

#include "core/Json.h"
#include <array>
#include <chrono>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace infinite {

class SoundHistory {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr size_t nameCapacity = 128;

    enum class Category { Ambient, Weather, Music, Mob, Combat, Interaction, Movement, Block, Other };

    struct Listener {
        std::array<float, 3> eye;
        std::array<float, 3> right;
        std::array<float, 3> forward;
    };

    struct Location {
        double angle;
        double distance;
        bool nearby;
    };

    static Category classify(std::string_view name);
    static std::string categoryName(Category category);
    static std::string label(std::string_view name, Category category);

    bool record(uint64_t world, std::string_view name, bool spatial, std::array<float, 3> position,
        float volume, float pitch, Clock::time_point time);
    void clear();
    void selectWorld(uint64_t world);
    Json recent(uint64_t world, Clock::time_point now) const;
    Json subtitles(uint64_t world, const Listener* listener, Clock::time_point now, float radius) const;
    Json compass(uint64_t world, const Listener& listener, Clock::time_point now, float radius) const;

private:
    static constexpr size_t capacity = 96;
    static constexpr std::chrono::milliseconds coalesceWindow{450};
    static constexpr std::chrono::milliseconds recentWindow{8000};
    static constexpr std::chrono::milliseconds subtitleWindow{2600};
    static constexpr std::chrono::milliseconds compassWindow{5000};
    static constexpr size_t recentLimit = 32;
    static constexpr size_t subtitleLimit = 6;
    static constexpr size_t compassLimit = 24;

    struct Sample {
        std::array<char, nameCapacity> name{};
        size_t nameLength = 0;
        Category category = Category::Other;
        uint64_t world = 0;
        uint64_t serial = 0;
        std::array<float, 3> position{};
        float volume = 0;
        float pitch = 0;
        uint32_t repeatCount = 1;
        bool spatial = false;
        Clock::time_point time{};
    };

    static Location locate(const Sample& sample, const Listener& listener);
    static std::string_view text(const Sample& sample);
    static cJSON* appendSample(cJSON* target, const Sample& sample, Clock::time_point now);

    mutable std::mutex mutex;
    std::array<Sample, capacity> samples{};
    size_t count = 0;
    uint64_t trackedWorld = 0;
    uint64_t serial = 0;
};

}

