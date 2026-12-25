#pragma once

#include "core/Json.h"
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

namespace infinite::game {

class EntityOutline {
public:
    struct Style {
        uint32_t color;
        float lineWidth;
        float glow;
        bool throughWalls;
    };

    static constexpr int minLineWidth = 1;
    static constexpr int maxLineWidth = 5;

    static Json schema();
    Json status(bool ready) const;
    Json toggle(bool ready);
    Json setEnabled(bool ready, bool enabled);
    Json configure(bool ready, const cJSON& request);
    void restoreSettings(const cJSON& values);
    bool enabled() const;
    bool throughWalls() const;
    Style style() const;
    void recordStats(size_t entities, size_t triangles);
    void reset(bool session);
    void leave();
    void failed(const Error& failure);

private:
    Json statusLocked(bool ready) const;
    void clearStatsLocked();

    mutable std::mutex mutex;
    bool active = false;
    bool seeThrough = true;
    int strokeWidth = 2;
    int glowValue = 100;
    uint32_t tint = 0xffffffffU;
    std::string tintHex = "#FFFFFF";
    size_t entityCount = 0;
    size_t triangleCount = 0;
    std::string error;
};

}
