#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>

namespace infinite::trajectory {

using Point = std::array<double, 3>;
Point add(const Point& left, const Point& right);
Point scale(const Point& point, double factor);
Point difference(const Point& target, const Point& origin);
double length(const Point& point);
bool valid(const Point& point);

enum class Kind { Bow, Trident, Pearl, Snowball, Egg, Potion, Experience };
enum class Medium { Air, Liquid, Unknown };
enum class Trace { Unknown, Clear, Block, Entity };
struct Hit {
    Trace type = Trace::Unknown;
    Point point{};
    uint8_t face = 0;
    uint64_t entity = 0;
};
struct Target {
    uint64_t key;
    Point lower, upper;
};
struct Flight {
    Point origin, velocity;
    double baseSpeed, gravity, airDrag, liquidDrag;
};
struct Path {
    std::array<Point, 161> points{};
    size_t size = 0;
    Hit hit{};
    double duration = 0;
};

std::optional<Kind> projectileKind(std::string_view name);
bool supports(std::string_view name);
std::optional<Flight> launch(std::string_view name, const Point& position, const Point& bowPosition,
    const Point& displacement, double pitch, double yaw, std::optional<int> useTicks);
Hit nearestHit(const Point& start, const Point& end, Hit block, std::span<const Target> targets);
Path predict(const Flight& flight, const std::function<Medium(const Point&)>& medium,
    const std::function<Hit(const Point&, const Point&)>& trace);
Point normal(uint8_t face);
bool walkCells(const Point& start, const Point& end, const std::function<bool(int, int, int)>& visit);
std::optional<Path> interpolate(const Path& previous, const Path& current, double fraction);

}
