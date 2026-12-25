#include "ChestDiscovery.h"
#include <cmath>

namespace infinite::chest {
namespace {
constexpr unsigned width = 12, volume = width * width * width;
constexpr double radius = 5.4;
int centered(unsigned index) {
    if (index % 2 == 0) return static_cast<int>(width / 2 - 1 - index / 2);
    return static_cast<int>(width / 2 + index / 2);
}
}

std::optional<Location> identify(Position position, const Pair& half, const std::optional<Pair>& other) {
    if (!half.partner) return Location{position, {}};
    if (!other || other->partner != position || other->lead == half.lead) return {};
    if (half.lead) return Location{position, half.partner};
    return Location{*half.partner, position};
}

Discovery::Discovery(std::array<float, 3> center) : center(center) {
    for (size_t axis = 0; axis < center.size(); ++axis)
        minimum[axis] = static_cast<int32_t>(std::ceil(center[axis] - radius - 0.5));
}

bool Discovery::done() const { return cursor == volume; }

std::optional<Position> Discovery::next() {
    if (done()) return {};
    const unsigned cell = cursor++;
    const Position result{minimum[0] + centered(cell % width), minimum[1] + centered(cell / (width * width)),
        minimum[2] + centered(cell / width % width)};
    const double x = result[0] + 0.5 - center[0], y = result[1] + 0.5 - center[1], z = result[2] + 0.5 - center[2];
    if (x * x + y * y + z * z > radius * radius) return {};
    return result;
}

}
