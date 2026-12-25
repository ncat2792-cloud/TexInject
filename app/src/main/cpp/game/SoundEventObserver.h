#pragma once

#include "FeatureRegistry.h"
#include "services/EventHistory.h"
#include "services/SoundHistory.h"
#include "services/SpatialAudio.h"
#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace infinite::game {

class HookManager;
class Signatures;

class SoundEventObserver {
public:
    enum class Kind { Subtitles, Compass, Shaping, Spatial };
    using Clock = SoundHistory::Clock;

    void install(Signatures& signatures, HookManager& hooks);
    void failed(const Error& error);
    bool ready() const { return installed.load(std::memory_order_acquire); }
    void setWorld(uint64_t world);
    void setListener(std::optional<SoundHistory::Listener> listener);
    void reset(bool session);

    Json status(Kind kind, uint64_t world) const;
    Json toggle(Kind kind);
    Json setEnabled(Kind kind, bool enabled);
    Json configureShaping(const cJSON& request);
    Json configureSpatial(const cJSON& request);
    bool enabled(Kind kind) const;
    bool spatialReady() const;
    Json recent(uint64_t world) const;
    Json events(uint64_t world, std::string_view expectedWorld, std::string_view cursor);
    Json subtitles(uint64_t world, const std::optional<SoundHistory::Listener>& listener) const;
    Json compass(uint64_t world, const SoundHistory::Listener& listener) const;

    static Feature descriptor(Kind kind);
    static Json shapingSchema();
    static Json spatialSchema();

private:
    struct Vec3 { float x, y, z; };
    using Play3D = int32_t (*)(void*, const std::string*, const Vec3*, float, float);
    using Play2D = int32_t (*)(void*, const std::string*, float, float);
    struct Field { const char* key; const char* label; const char* unit; int minimum, maximum, initial; };
    struct Shaping {
        int ambientPercent;
        int mobPercent;
        int interfacePercent;
        int combatPercent;
        int pitchPercent;
    };
    struct Applied { float volume; float pitch; };

    static constexpr Field ambient{"ambientPercent", "环境音量", "%", 50, 150, 90};
    static constexpr Field mob{"mobPercent", "生物音量", "%", 75, 150, 110};
    static constexpr Field interface{"interfacePercent", "界面音量", "%", 50, 150, 100};
    static constexpr Field combat{"combatPercent", "战斗音量", "%", 75, 150, 110};
    static constexpr Field pitch{"pitchPercent", "整体音调", "%", 80, 125, 100};

    static int setting(const cJSON& request, const Field& field);
    static int32_t hook3D(void* engine, const std::string* name, const Vec3* position, float volume, float pitch);
    static int32_t hook2D(void* engine, const std::string* name, float volume, float pitch);
    Applied shape(std::string_view name, bool spatial, const std::array<float, 3>* position, float volume, float pitch) const;
    void observe(std::string_view name, bool spatial, std::array<float, 3> position, float volume, float pitch);

    std::atomic<bool> installed{false};
    std::atomic<uint64_t> worldRevision{0};
    Play3D original3D = nullptr;
    Play2D original2D = nullptr;
    SoundHistory history;
    EventHistory eventStream;
    SpatialAudio spatialAudio;
    std::optional<SoundHistory::Listener> listener;
    mutable std::mutex mutex;
    bool subtitlesEnabled = false;
    bool compassEnabled = false;
    bool shapingEnabled = false;
    Shaping shapingSettings{ambient.initial, mob.initial, interface.initial, combat.initial, pitch.initial};
    uint64_t rejectedNames = 0;
    std::string failure;
};

}


