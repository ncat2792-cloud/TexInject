#include "Trajectory.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <limits>
#include <numbers>

namespace infinite::trajectory {
namespace {
struct Parameters {
    Kind kind;
    double power, gravity, airDrag = .99, liquidDrag = .6, pitch = 0, originY = -.1;
};
std::optional<Parameters> parameters(std::string_view item) {
    if (item == "minecraft:bow") return Parameters{Kind::Bow, 5, .05};
    if (item == "minecraft:trident") return Parameters{Kind::Trident, 4, .1, .99, .99};
    if (item == "minecraft:ender_pearl") return Parameters{Kind::Pearl, 1.5, .025, 1, 1, 0, 0};
    if (item == "minecraft:snowball") return Parameters{Kind::Snowball, 1.5, .03};
    if (item == "minecraft:egg" || item == "minecraft:blue_egg" || item == "minecraft:brown_egg")
        return Parameters{Kind::Egg, 1.5, .03, .99, .6, 0, 0};
    if (item == "minecraft:splash_potion" || item == "minecraft:lingering_potion")
        return Parameters{Kind::Potion, .5, .05, .99, .6, -20, 0};
    if (item == "minecraft:experience_bottle") return Parameters{Kind::Experience, .5, .05, .99, .6, -20, 0};
    return std::nullopt;
}

double dot(const Point& a, const Point& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

std::optional<double> intersection(const Point& start, const Point& delta, const Target& target) {
    double entry = 0, exit = 1;
    for (size_t axis = 0; axis < start.size(); ++axis) {
        if (delta[axis] == 0) {
            if (start[axis] < target.lower[axis] || start[axis] > target.upper[axis]) return std::nullopt;
            continue;
        }
        const double first = (target.lower[axis] - start[axis]) / delta[axis];
        const double last = (target.upper[axis] - start[axis]) / delta[axis];
        entry = std::max(entry, std::min(first, last));
        exit = std::min(exit, std::max(first, last));
        if (entry > exit) return std::nullopt;
    }
    return entry;
}

Point atTime(const Path& path, double time) {
    if (time >= path.duration) return path.points[path.size - 1];
    const size_t index = std::min(static_cast<size_t>(time), path.size - 2);
    double end = static_cast<double>(index + 1);
    if (index + 2 == path.size) end = path.duration;
    const double fraction = (time - index) / (end - index);
    return add(path.points[index], scale(difference(path.points[index + 1], path.points[index]), fraction));
}
}

Point add(const Point& a, const Point& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
Point scale(const Point& p, double factor) { return {p[0] * factor, p[1] * factor, p[2] * factor}; }
Point difference(const Point& target, const Point& origin) { return add(target, scale(origin, -1)); }
double length(const Point& point) { return std::sqrt(dot(point, point)); }

bool valid(const Point& point) {
    return std::abs(point[0]) <= 30'000'000 && std::abs(point[1]) <= 4096 && std::abs(point[2]) <= 30'000'000;
}

std::optional<Kind> projectileKind(std::string_view name) {
    const std::optional<Parameters> item = parameters(name);
    if (!item) return std::nullopt;
    return item->kind;
}

bool supports(std::string_view name) { return projectileKind(name).has_value(); }

std::optional<Flight> launch(std::string_view name, const Point& position, const Point& bowPosition,
    const Point& displacement, double pitch, double yaw, std::optional<int> useTicks) {
    const std::optional<Parameters> item = parameters(name);
    if (!item || !std::isfinite(pitch) || !std::isfinite(yaw) ||
        std::abs(pitch) > 90.1 || std::abs(yaw) > 36'000) return std::nullopt;
    double power = item->power;
    if (useTicks && item->kind == Kind::Bow) {
        const double charge = std::min(*useTicks / 20.0, 1.0);
        const double factor = (charge * charge + 2 * charge) / 3;
        if (factor < .1) return std::nullopt;
        power *= factor;
    }
    if (useTicks && item->kind == Kind::Trident && *useTicks < 10) return std::nullopt;
    Point origin = position;
    Point inherited = displacement;
    if (item->kind == Kind::Bow) {
        origin = bowPosition;
        inherited = {};
    }
    origin[1] += item->originY;
    constexpr double radians = std::numbers::pi / 180;
    const double elevation = (pitch + item->pitch) * radians;
    const double heading = std::remainder(yaw, 360.) * radians;
    const Point direction{-std::sin(heading) * std::cos(elevation), -std::sin(elevation), std::cos(heading) * std::cos(elevation)};
    return Flight{origin, add(scale(direction, power), inherited), power, item->gravity, item->airDrag, item->liquidDrag};
}

Hit nearestHit(const Point& start, const Point& end, Hit best, std::span<const Target> targets) {
    if (best.type == Trace::Unknown) return best;
    const Point delta = difference(end, start);
    double nearest = 1;
    if (best.type == Trace::Block) nearest = length(difference(best.point, start)) / length(delta);
    for (const Target& target : targets) {
        const std::optional<double> fraction = intersection(start, delta, target);
        if (!fraction || *fraction >= nearest) continue;
        nearest = *fraction;
        best = {Trace::Entity, add(start, scale(delta, nearest)), 0, target.key};
    }
    return best;
}

Path predict(const Flight& flight, const std::function<Medium(const Point&)>& medium,
    const std::function<Hit(const Point&, const Point&)>& trace) {
    Path path;
    const double speed = length(flight.velocity);
    if (!valid(flight.origin) || !std::isfinite(speed) || speed < .01 || speed > 16) return path;
    Point position = flight.origin;
    Point velocity = flight.velocity;
    path.points[path.size++] = position;
    double travelled = 0;
    while (path.size < path.points.size()) {
        const Point next = add(position, velocity);
        const double distance = length(velocity);
        if (!valid(next) || travelled + distance > 192 || distance < .005) break;
        const Medium material = medium(position);
        if (material == Medium::Unknown) break;
        const Hit hit = trace(position, next);
        if (hit.type == Trace::Unknown) break;
        if (hit.type == Trace::Block || hit.type == Trace::Entity) {
            const double impact = length(difference(hit.point, position));
            if (!valid(hit.point) || impact > distance + .05) break;
            path.duration += std::min(impact / distance, 1.);
            path.points[path.size++] = hit.point;
            path.hit = hit;
            return path;
        }
        path.points[path.size++] = next;
        ++path.duration;
        travelled += distance;
        position = next;
        velocity = scale(velocity, material == Medium::Liquid ? flight.liquidDrag : flight.airDrag);
        velocity[1] -= flight.gravity;
    }
    return path;
}

Point normal(uint8_t face) {
    constexpr Point directions[]{{0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}};
    assert(face < std::size(directions));
    return directions[face];
}

bool walkCells(const Point& start, const Point& end, const std::function<bool(int, int, int)>& visit) {
    const Point delta = difference(end, start);
    constexpr double infiniteDistance = std::numeric_limits<double>::infinity();
    std::array<int, 3> cell{}, finish{}, step{};
    Point crossing{}, stride{};
    for (size_t axis = 0; axis < 3; ++axis) {
        cell[axis] = static_cast<int>(std::floor(start[axis]));
        finish[axis] = static_cast<int>(std::floor(end[axis]));
        crossing[axis] = infiniteDistance;
        stride[axis] = infiniteDistance;
        if (delta[axis] == 0) continue;
        step[axis] = delta[axis] > 0 ? 1 : -1;
        stride[axis] = std::abs(1 / delta[axis]);
        const int boundary = cell[axis] + (step[axis] > 0);
        crossing[axis] = (boundary - start[axis]) / delta[axis];
    }
    constexpr unsigned visitLimit = 32;
    for (unsigned iteration = 0; iteration < visitLimit; ++iteration) {
        if (!visit(cell[0], cell[1], cell[2])) return false;
        if (cell == finish) return true;
        const size_t axis = static_cast<size_t>(std::ranges::min_element(crossing) - crossing.begin());
        cell[axis] += step[axis];
        crossing[axis] += stride[axis];
    }
    return false;
}

std::optional<Path> interpolate(const Path& previous, const Path& current, double fraction) {
    assert(fraction >= 0 && fraction <= 1);
    if (previous.size < 2 || current.size < 2 || previous.duration <= 0 || current.duration <= 0 ||
        previous.hit.type != current.hit.type || length(difference(previous.points[0], current.points[0])) > 4)
        return std::nullopt;
    const Point before = difference(previous.points[1], previous.points[0]);
    const Point after = difference(current.points[1], current.points[0]);
    if (dot(before, after) < .5 * length(before) * length(after)) return std::nullopt;
    if (current.hit.type == Trace::Entity && previous.hit.entity != current.hit.entity) return std::nullopt;
    if (current.hit.type == Trace::Block && (previous.hit.face != current.hit.face ||
        std::abs(dot(difference(previous.hit.point, current.hit.point), normal(current.hit.face))) > .001))
        return std::nullopt;
    const double common = std::min(previous.duration, current.duration);
    const bool landed = current.hit.type == Trace::Block || current.hit.type == Trace::Entity;
    Path result;
    result.duration = common;
    if (landed) result.duration = std::lerp(previous.duration, current.duration, fraction);
    result.size = static_cast<size_t>(std::ceil(result.duration)) + 1;
    for (size_t index = 0; index < result.size; ++index) {
        const double time = std::min(static_cast<double>(index), result.duration);
        double oldTime = time, newTime = time;
        if (landed) {
            oldTime = time * previous.duration / result.duration;
            newTime = time * current.duration / result.duration;
        }
        const Point start = atTime(previous, oldTime);
        const Point end = atTime(current, newTime);
        result.points[index] = add(start, scale(difference(end, start), fraction));
    }
    if (landed) {
        result.hit = current.hit;
        result.hit.point = result.points[result.size - 1];
    }
    return result;
}

}
