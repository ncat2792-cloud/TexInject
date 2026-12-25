#pragma once

#include "core/Json.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace infinite {

class PlayerRender {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr int64_t lifetimeMs = 1000;
    static constexpr size_t maxEffects = 32;

    struct Appearance {
        double scale;
        double glow;
        uint32_t color;
    };
    struct SilhouetteStyle {
        uint32_t color;
        float fill;
        float wave;
        float borderPx;
        float glowPadPx;
        float glow;
        float phase;
    };
    struct FrozenPose {
        std::array<float, 3> eye{};
        std::vector<std::array<std::array<float, 3>, 4>> faces;
        std::vector<std::array<std::array<float, 3>, 2>> edges;
    };
    struct Effect {
        Clock::time_point born{};
        bool jump = false;
        std::array<float, 3> feet{};
        std::shared_ptr<FrozenPose> pose;
    };
    struct RenderFrame {
        uint32_t color = 0xffffffffU;
        float glow = 1.0f;
        float fill = 0.25f;
        float wave = 0.20f;
        float haloRadiusPx = 16.0f;
        std::vector<Effect> effects;
    };

    static Json schema();
    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool enabled);
    void configure(const cJSON& request);
    void observe(uint64_t world, std::array<double, 3> feet, Clock::time_point now);
    void observeMovement(uint64_t world, bool onGround, std::array<float, 3> feet, uint64_t runtimeId,
        Clock::time_point now);
    void observeJumpPacket(uint64_t flags, uint64_t tick, Clock::time_point now);
    void observeHurtPacket(uint64_t world, std::string_view packetBody, Clock::time_point now);
    bool beginRenderFrame(uint64_t world, Clock::time_point now);
    void finishPoseCapture(std::shared_ptr<FrozenPose> pose);
    bool hasRenderWork(uint64_t world) const;
    std::optional<RenderFrame> renderFrame(uint64_t world, Clock::time_point now, Appearance appearance) const;
    std::optional<SilhouetteStyle> silhouette(uint64_t world, Clock::time_point now, Appearance appearance) const;
    void reset(bool session);
    void fail(const Error& error);
    bool enabled() const;

private:
    struct Field { const char* key; const char* label; double minimum, maximum, initial; };
    struct Notice {
        Clock::time_point born{};
        std::array<float, 3> feet{};
        bool jump = false;
    };
    static constexpr Field fill{"fill", "内部填充", 0.0, 1.0, 0.25};
    static constexpr Field wave{"wave", "波动幅度", 0.0, 1.0, 0.20};
    static constexpr Field halo{"haloRadius", "光环半径", 0.5, 6.0, 1.8};
    static double setting(const cJSON& request, const Field& field);
    Json statusLocked(bool ready) const;
    void clearRuntimeLocked();
    void pushNoticeLocked(Notice notice);

    mutable std::mutex mutex;
    bool active = false;
    double fillValue = fill.initial;
    double waveValue = wave.initial;
    double haloRadius = halo.initial;
    uint64_t revision = 0;
    uint64_t localRuntimeId = 0;
    std::array<double, 3> position{};
    Clock::time_point updated{};
    Clock::time_point started{};
    std::array<float, 3> groundFeet{};
    bool groundSampled = false;
    bool seenJumpTick = false;
    uint64_t lastJumpTick = 0;
    Clock::time_point lastHurtAccepted{};
    bool hasLastHurt = false;
    std::vector<Clock::time_point> pendingHurts;
    std::vector<Notice> notices;
    std::vector<Effect> effects;
    size_t firstNewEffect = 0;
    bool awaitingPose = false;
    std::string error;
};

}
