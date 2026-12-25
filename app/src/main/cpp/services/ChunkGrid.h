#pragma once

#include "core/Json.h"
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>

namespace infinite {

class ChunkGrid {
public:
    enum class Mode { Both, Surface, Wire };
    enum class Style { Mesh, Boundary, Current };
    struct Point {
        int32_t x, y, z;
        bool operator==(const Point&) const = default;
    };
    struct Segment { Point from, to; Style style; };
    static constexpr int32_t edge = 16;
    static constexpr int32_t low = -2 * edge, high = 3 * edge;
    static constexpr size_t count = 468;
    static const std::array<Segment, count>& segments();
    using Clock = std::chrono::steady_clock;
    struct Frame {
        Point section;
        uint64_t world, generation;
        Clock::time_point time;
        Mode mode;
    };

    bool enabled() const { return active.load(); }
    void setEnabled(bool enable);
    void failed(uint64_t generation, const std::string& message);
    Json status() const;
    static Json schema();
    Json configure(std::string_view mode);
    void observe(uint64_t world, const std::array<float, 3>& position);
    void leave();
    std::optional<Frame> frame(uint64_t world) const;
    Json page(uint64_t world, const cJSON& args) const;

private:
    static constexpr Mode defaultMode = Mode::Both;
    mutable std::mutex mutex;
    std::atomic<bool> active{false};
    uint64_t generation = 0;
    Mode mode = defaultMode;
    std::optional<Frame> latest;
    std::string error;
};

}
