#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace infinite::chest {

using Position = std::array<int32_t, 3>;
struct Pair { bool lead; std::optional<Position> partner; };
struct Location {
    Position lead;
    std::optional<Position> partner;
    bool contains(Position position) const { return position == lead || partner == position; }
    bool operator==(const Location&) const = default;
};
std::optional<Location> identify(Position position, const Pair& half, const std::optional<Pair>& other);

class Discovery {
public:
    explicit Discovery(std::array<float, 3> center);
    std::optional<Position> next();
    bool done() const;
private:
    std::array<float, 3> center;
    Position minimum;
    unsigned cursor = 0;
};

}
