#include "TrajectoryGeometry.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace infinite::render {
namespace {
using trajectory::Point;

void segment(std::vector<Primitive>& output, const Point& start, const Point& end, uint32_t rgb,
    float width, double alpha) {
    // WorldBatch and WorldGlow unpack ARGB (alpha in bits 24..31).
    const uint32_t byteAlpha = static_cast<uint32_t>(std::clamp(alpha, 0.0, 1.0) * 255.0);
    const uint32_t argb = (byteAlpha << 24U) | (rgb & 0x00ffffffU);
    output.push_back({{start[0], start[1], start[2], end[0], end[1], end[2]}, argb, width, false});
}
}

void trajectoryGeometry(const trajectory::Path& path, uint32_t color, int glow, int width, int marker,
    std::vector<Primitive>& output) {
    (void)glow;
    if (path.size < 2) return;
    const float lineWidth = 5.f * width / 100;
    for (size_t index = 1; index < path.size; ++index) {
        double alpha = .96;
        if (path.hit.type == trajectory::Trace::Unknown)
            alpha = std::min(alpha, (path.size - index) / 8.);
        segment(output, path.points[index - 1], path.points[index], color, lineWidth, alpha);
    }
    if (path.hit.type != trajectory::Trace::Block) return;
    const Point normal = trajectory::normal(path.hit.face);
    const Point u = normal[1] != 0 ? Point{1, 0, 0} : Point{0, 1, 0};
    const Point v{normal[1] * u[2] - normal[2] * u[1], normal[2] * u[0] - normal[0] * u[2],
        normal[0] * u[1] - normal[1] * u[0]};
    const Point center = trajectory::add(path.hit.point, trajectory::scale(normal, .012));
    const double radius = .23 * marker / 100;
    const double cross = .09 * marker / 100;
    const auto position = [&](double angle) {
        const Point x = trajectory::scale(u, radius * std::cos(angle));
        const Point y = trajectory::scale(v, radius * std::sin(angle));
        return trajectory::add(center, trajectory::add(x, y));
    };
    Point previous = position(0);
    constexpr size_t sections = 32;
    for (size_t index = 1; index <= sections; ++index) {
        const Point next = position(2 * std::numbers::pi * index / sections);
        segment(output, previous, next, color, 3.7f, 1.0);
        previous = next;
    }
    for (const Point& axis : {u, v}) {
        const Point start = trajectory::add(center, trajectory::scale(axis, -cross));
        const Point end = trajectory::add(center, trajectory::scale(axis, cross));
        segment(output, start, end, color, 3.2f, 1.0);
    }
}
}
