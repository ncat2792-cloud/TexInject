#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace infinite::building {

enum class ShapeKind : uint8_t {
    Boxes = 0,
    Cross = 1,
    Hash = 2,
    FlatFloor = 3,
    Tripwire = 4,
    TripwireHook = 5
};

enum class ConnectKind : uint8_t {
    None = 0,
    Pane = 1,
    Fence = 2,
    Wall = 3,
    Tripwire = 4
};

struct ShapeBox {
    std::array<float, 3> min;
    std::array<float, 3> max;
};

struct BlockShape {
    std::array<ShapeBox, 2> boxes{};
    uint8_t count = 1;
    ShapeKind kind = ShapeKind::Boxes;
    ConnectKind connect = ConnectKind::None;
    uint8_t direction = 0;
    bool opaqueCube = true;
    bool cutout = false;
    bool translucent = false;
    bool doublePlantUpperLegacy = false;
};

struct CanonicalBlock {
    std::string name;
    uint16_t aux = 0;
    bool variantMatters = false;
};

struct MaterialRequirement {
    std::string key;
    uint32_t itemMultiplier = 1;
};

BlockShape projectionBlockShape(std::string_view bedrockId, uint16_t aux, std::string_view states);
CanonicalBlock canonicalizeProjectionBlock(std::string_view rawId, uint16_t aux);
MaterialRequirement projectionMaterialKey(std::string_view rawId, uint16_t aux);
bool isProjectionAir(std::string_view rawId);
std::array<float, 4> projectionFallbackTint(std::string_view bedrockId, uint16_t aux);

}
