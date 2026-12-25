#pragma once

#include "services/SoundHistory.h"
#include "core/Json.h"
#include <array>
#include <mutex>
#include <optional>
#include <string>

namespace infinite {

class SpatialAudio {
public:
    static Json schema();
    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool enabled);
    void configure(const cJSON& request);
    float apply(const std::optional<SoundHistory::Listener>& listener, std::array<float, 3> position,
        float volume) const;
    void reset(bool session);
    void fail(const Error& error);
    bool enabled() const;

private:
    struct Field { const char* key; const char* label; const char* unit; int minimum, maximum, initial; };
    struct Settings {
        int rearPercent;
        int sidePercent;
        int nearBoostPercent;
        int nearRadius;
        int farPercent;
        int farStart;
    };
    static constexpr Field rear{"rearPercent", "后向保留", "%", 20, 100, 65};
    static constexpr Field side{"sidePercent", "侧向保留", "%", 40, 100, 80};
    static constexpr Field nearBoost{"nearBoostPercent", "近距离增强", "%", 0, 60, 15};
    static constexpr Field nearRadiusField{"nearRadius", "近场距离", "格", 2, 12, 5};
    static constexpr Field far{"farPercent", "远场保留", "%", 25, 100, 75};
    static constexpr Field farStartField{"farStart", "远场起点", "格", 8, 96, 32};
    static int setting(const cJSON& request, const Field& field);
    Json statusLocked(bool ready) const;

    mutable std::mutex mutex;
    bool active = false;
    Settings settings{rear.initial, side.initial, nearBoost.initial, nearRadiusField.initial,
        far.initial, farStartField.initial};
    std::string error;
};

}
