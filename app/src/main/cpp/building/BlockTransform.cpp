#include "BlockTransform.h"
#include <algorithm>
#include <cassert>
#include <initializer_list>

namespace infinite::building {
namespace {

constexpr std::array<std::array<int32_t, 3>, 6> kFaceNormals{{
    {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}
}};

// Bedrock command metadata direction tables (3D vectors).
constexpr std::array<std::array<int32_t, 3>, 6> kSixWay{{
    {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}
}};
constexpr std::array<std::array<int32_t, 3>, 6> kEndRod{{
    {0, -1, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}
}};
constexpr std::array<std::array<int32_t, 3>, 6> kAttachment{{
    {0, -1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, 1, 0}
}};
constexpr std::array<std::array<int32_t, 3>, 4> kHorizontal{{
    {0, 0, 1}, {-1, 0, 0}, {0, 0, -1}, {1, 0, 0}
}};
constexpr std::array<std::array<int32_t, 3>, 4> kStairs{{
    {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}
}};
constexpr std::array<std::array<int32_t, 3>, 4> kDoors{{
    {1, 0, 0}, {0, 0, 1}, {-1, 0, 0}, {0, 0, -1}
}};
constexpr std::array<std::array<int32_t, 3>, 4> kTrapdoors{{
    {0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}
}};

constexpr int32_t negCell(int32_t v) noexcept { return -v - 1; }
constexpr int32_t negLocal(int32_t v) noexcept { return 15 - v; }

std::array<int32_t, 3> rotXCell(std::array<int32_t, 3> p, int angle) noexcept {
    switch (angle) {
    case 90:  return {p[0], negCell(p[2]), p[1]};
    case 180: return {p[0], negCell(p[1]), negCell(p[2])};
    case 270: return {p[0], p[2], negCell(p[1])};
    default:  return p;
    }
}

std::array<int32_t, 3> rotYCell(std::array<int32_t, 3> p, int angle) noexcept {
    switch (angle) {
    case 90:  return {negCell(p[2]), p[1], p[0]};
    case 180: return {negCell(p[0]), p[1], negCell(p[2])};
    case 270: return {p[2], p[1], negCell(p[0])};
    default:  return p;
    }
}

std::array<int32_t, 3> rotXLocal(std::array<int32_t, 3> p, int angle) noexcept {
    switch (angle) {
    case 90:  return {p[0], negLocal(p[2]), p[1]};
    case 180: return {p[0], negLocal(p[1]), negLocal(p[2])};
    case 270: return {p[0], p[2], negLocal(p[1])};
    default:  return p;
    }
}

std::array<int32_t, 3> rotYLocal(std::array<int32_t, 3> p, int angle) noexcept {
    switch (angle) {
    case 90:  return {negLocal(p[2]), p[1], p[0]};
    case 180: return {negLocal(p[0]), p[1], negLocal(p[2])};
    case 270: return {p[2], p[1], negLocal(p[0])};
    default:  return p;
    }
}

std::array<int32_t, 3> rotXVec(std::array<int32_t, 3> v, int angle) noexcept {
    switch (angle) {
    case 90:  return {v[0], -v[2], v[1]};
    case 180: return {v[0], -v[1], -v[2]};
    case 270: return {v[0], v[2], -v[1]};
    default:  return v;
    }
}

std::array<int32_t, 3> rotYVec(std::array<int32_t, 3> v, int angle) noexcept {
    switch (angle) {
    case 90:  return {-v[2], v[1], v[0]};
    case 180: return {-v[0], v[1], -v[2]};
    case 270: return {v[2], v[1], -v[0]};
    default:  return v;
    }
}

std::array<float, 3> rotXUnit(std::array<float, 3> p, int angle) noexcept {
    switch (angle) {
    case 90:  return {p[0], 1.0f - p[2], p[1]};
    case 180: return {p[0], 1.0f - p[1], 1.0f - p[2]};
    case 270: return {p[0], p[2], 1.0f - p[1]};
    default:  return p;
    }
}

std::array<float, 3> rotYUnit(std::array<float, 3> p, int angle) noexcept {
    switch (angle) {
    case 90:  return {1.0f - p[2], p[1], p[0]};
    case 180: return {1.0f - p[0], p[1], 1.0f - p[2]};
    case 270: return {p[2], p[1], 1.0f - p[0]};
    default:  return p;
    }
}

std::array<float, 3> rotXUnitVec(std::array<float, 3> v, int angle) noexcept {
    switch (angle) {
    case 90:  return {v[0], -v[2], v[1]};
    case 180: return {v[0], -v[1], -v[2]};
    case 270: return {v[0], v[2], -v[1]};
    default:  return v;
    }
}

std::array<float, 3> rotYUnitVec(std::array<float, 3> v, int angle) noexcept {
    switch (angle) {
    case 90:  return {-v[2], v[1], v[0]};
    case 180: return {-v[0], v[1], -v[2]};
    case 270: return {v[2], v[1], -v[0]};
    default:  return v;
    }
}

bool endsWith(std::string_view value, std::string_view suffix) noexcept {
    return value.size() >= suffix.size() && value.substr(value.size() - suffix.size()) == suffix;
}

bool oneOf(std::string_view value, std::initializer_list<std::string_view> candidates) noexcept {
    for (std::string_view c : candidates) {
        if (value == c) return true;
    }
    return false;
}

template <size_t N>
int findDir3D(const BlockTransform& t, int idx, const std::array<std::array<int32_t, 3>, N>& table) noexcept {
    if (idx < 0 || static_cast<size_t>(idx) >= N) return -1;
    const std::array<int32_t, 3> mapped = t.applyVec(table[static_cast<size_t>(idx)]);
    for (size_t i = 0; i < N; ++i) {
        if (table[i] == mapped) return static_cast<int>(i);
    }
    return -1;
}

template <size_t N>
int findDirY(int rotateY, int idx, const std::array<std::array<int32_t, 3>, N>& table) noexcept {
    if (idx < 0 || static_cast<size_t>(idx) >= N) return -1;
    const std::array<int32_t, 3> mapped = rotYVec(table[static_cast<size_t>(idx)], rotateY);
    for (size_t i = 0; i < N; ++i) {
        if (table[i] == mapped) return static_cast<int>(i);
    }
    return -1;
}

int remapAxis(const BlockTransform& t, int axis) noexcept {
    // 0:Y, 1:X, 2:Z
    const std::array<int32_t, 3> v = axis == 0 ? std::array<int32_t, 3>{0, 1, 0}
        : (axis == 1 ? std::array<int32_t, 3>{1, 0, 0} : std::array<int32_t, 3>{0, 0, 1});
    const std::array<int32_t, 3> r = t.applyVec(v);
    if (r[1] != 0) return 0;
    if (r[0] != 0) return 1;
    return 2;
}

int rotateRailShape(int rotateY, int shape) noexcept {
    if (shape == 0 || shape == 1) return ((rotateY / 90) & 1) ? (1 - shape) : shape;
    if (shape >= 2 && shape <= 5) {
        constexpr std::array<std::array<int32_t, 3>, 4> kAsc{{{1, 0, 0}, {-1, 0, 0}, {0, 0, -1}, {0, 0, 1}}};
        const int next = findDirY(rotateY, shape - 2, kAsc);
        return next >= 0 ? 2 + next : shape;
    }
    if (shape >= 6 && shape <= 9) {
        constexpr std::array<std::array<int32_t, 3>, 4> kCorner{{{1, 0, 1}, {-1, 0, 1}, {-1, 0, -1}, {1, 0, -1}}};
        const int next = findDirY(rotateY, shape - 6, kCorner);
        return next >= 0 ? 6 + next : shape;
    }
    return shape;
}

} // namespace

BlockTransform::BlockTransform(int rotateX, int rotateY, Document::Position origMin, Document::Position origMax)
    : rotateX_(rotateX), rotateY_(rotateY) {
    assert(validAngle(rotateX_));
    assert(validAngle(rotateY_));

    const std::array<int32_t, 3> c0 = applyCoord(origMin);
    const std::array<int32_t, 3> c1 = applyCoord(origMax);
    for (size_t a = 0; a < 3; ++a) {
        transformedMin_[a] = std::min(c0[a], c1[a]);
        transformedMax_[a] = std::max(c0[a], c1[a]);
        anchorDelta_[a] = origMin[a] - transformedMin_[a];
        anchoredMin_[a] = origMin[a];
        anchoredMax_[a] = transformedMax_[a] + anchorDelta_[a];
    }

    for (uint8_t f = 0; f < 6; ++f) {
        const std::array<int32_t, 3> rv = applyVec(kFaceNormals[f]);
        uint8_t mapped = f;
        for (uint8_t nf = 0; nf < 6; ++nf) {
            if (kFaceNormals[nf] == rv) {
                mapped = nf;
                break;
            }
        }
        faceMap_[f] = mapped;
        invFaceMap_[mapped] = f;
    }
}

std::array<int32_t, 3> BlockTransform::applyCoord(std::array<int32_t, 3> coord) const noexcept {
    return rotYCell(rotXCell(coord, rotateX_), rotateY_);
}

std::array<int32_t, 3> BlockTransform::inverseCoord(std::array<int32_t, 3> coord) const noexcept {
    const int invY = (360 - rotateY_) % 360;
    const int invX = (360 - rotateX_) % 360;
    return rotXCell(rotYCell(coord, invY), invX);
}

std::array<int32_t, 3> BlockTransform::applyLocal(std::array<int32_t, 3> local) const noexcept {
    return rotYLocal(rotXLocal(local, rotateX_), rotateY_);
}

std::array<int32_t, 3> BlockTransform::inverseLocal(std::array<int32_t, 3> local) const noexcept {
    const int invY = (360 - rotateY_) % 360;
    const int invX = (360 - rotateX_) % 360;
    return rotXLocal(rotYLocal(local, invY), invX);
}

std::array<int32_t, 3> BlockTransform::applyVec(std::array<int32_t, 3> v) const noexcept {
    return rotYVec(rotXVec(v, rotateX_), rotateY_);
}

std::array<float, 3> BlockTransform::applyUnitPoint(std::array<float, 3> p) const noexcept {
    return rotYUnit(rotXUnit(p, rotateX_), rotateY_);
}

std::array<float, 3> BlockTransform::applyUnitVec(std::array<float, 3> v) const noexcept {
    return rotYUnitVec(rotXUnitVec(v, rotateX_), rotateY_);
}

ShapeBox BlockTransform::rotateBox(const ShapeBox& box) const noexcept {
    if (identity()) return box;
    const std::array<float, 3> a = applyUnitPoint(box.min);
    const std::array<float, 3> b = applyUnitPoint(box.max);
    return {
        {std::min(a[0], b[0]), std::min(a[1], b[1]), std::min(a[2], b[2])},
        {std::max(a[0], b[0]), std::max(a[1], b[1]), std::max(a[2], b[2])}
    };
}

uint8_t BlockTransform::rotateHorizontalDir(uint8_t dir) const noexcept {
    if (identity()) return dir & 0x03u;
    const int next = findDirY(rotateY_, static_cast<int>(dir & 0x03u), kHorizontal);
    return next >= 0 ? static_cast<uint8_t>(next) : static_cast<uint8_t>(dir & 0x03u);
}

uint16_t BlockTransform::rotateAux(std::string_view bedrockId, uint16_t aux) const noexcept {
    if (identity()) return aux;
    std::string_view name = bedrockId;
    if (name.starts_with("minecraft:")) name.remove_prefix(10);
    if (const size_t bracket = name.find('['); bracket != std::string_view::npos) name = name.substr(0, bracket);

    const auto remapY = [&](uint16_t mask, const auto& table) -> uint16_t {
        const int next = findDirY(rotateY_, static_cast<int>(aux & mask), table);
        return next >= 0 ? static_cast<uint16_t>((aux & ~mask) | static_cast<uint16_t>(next)) : aux;
    };
    const auto remap3D = [&](uint16_t mask, const auto& table) -> uint16_t {
        const int next = findDir3D(*this, static_cast<int>(aux & mask), table);
        return next >= 0 ? static_cast<uint16_t>((aux & ~mask) | static_cast<uint16_t>(next)) : remapY(mask, table);
    };

    if (endsWith(name, "_stairs")) {
        uint16_t out = aux;
        if (rotateX_ == 180) {
            out ^= 4u;
            const int d = static_cast<int>(out & 3u);
            if (d == 2 || d == 3) out = static_cast<uint16_t>((out & ~3u) | (d == 2 ? 3u : 2u));
        }
        const int next = findDirY(rotateY_, static_cast<int>(out & 3u), kStairs);
        if (next >= 0) out = static_cast<uint16_t>((out & ~3u) | static_cast<uint16_t>(next));
        return out;
    }
    if (endsWith(name, "trapdoor")) {
        uint16_t out = aux;
        if (rotateX_ == 180) {
            out ^= 4u;
            const int d = static_cast<int>(out & 3u);
            if (d == 0 || d == 1) out = static_cast<uint16_t>((out & ~3u) | (d == 0 ? 1u : 0u));
        }
        const int next = findDirY(rotateY_, static_cast<int>(out & 3u), kTrapdoors);
        if (next >= 0) out = static_cast<uint16_t>((out & ~3u) | static_cast<uint16_t>(next));
        return out;
    }
    if (endsWith(name, "_slab") || name == "stone_slab" || name == "wooden_slab" ||
        name == "stone_block_slab" || name == "stone_block_slab2" ||
        name == "stone_block_slab3" || name == "stone_block_slab4") {
        return rotateX_ == 180 ? static_cast<uint16_t>(aux ^ 8u) : aux;
    }
    if (endsWith(name, "_door")) {
        return (aux & 8u) != 0 ? aux : remapY(3u, kDoors);
    }
    if (endsWith(name, "_hanging_sign")) {
        if ((aux & 0x100u) != 0) {
            const uint16_t rot = static_cast<uint16_t>((((aux >> 3u) & 15u) + (rotateY_ / 90) * 4) & 15u);
            return static_cast<uint16_t>((aux & ~0x78u) | (rot << 3u));
        }
        return remapY(7u, kSixWay);
    }
    if (name == "standing_sign" || name == "standing_banner" ||
        (endsWith(name, "_sign") && name != "wall_sign" && !endsWith(name, "_wall_sign"))) {
        const uint16_t rot = static_cast<uint16_t>(((aux & 15u) + (rotateY_ / 90) * 4) & 15u);
        return static_cast<uint16_t>((aux & ~15u) | rot);
    }
    if (oneOf(name, {"dropper", "dispenser", "observer", "piston", "sticky_piston",
                     "piston_arm_collision", "sticky_piston_arm_collision", "barrel",
                     "command_block", "repeating_command_block", "chain_command_block",
                     "lightning_rod", "undyed_shulker_box", "shulker_box"}) ||
        endsWith(name, "_shulker_box")) {
        return remap3D(7u, kSixWay);
    }
    if (name == "end_rod") return remap3D(7u, kEndRod);
    if (name == "wall_sign" || name == "wall_banner" || endsWith(name, "_wall_sign") ||
        oneOf(name, {"chest", "trapped_chest", "ender_chest", "furnace", "lit_furnace",
                     "blast_furnace", "lit_blast_furnace", "smoker", "lit_smoker", "ladder",
                     "hopper", "skull", "stonecutter_block"})) {
        return remapY(7u, kSixWay);
    }
    if (oneOf(name, {"torch", "soul_torch", "redstone_torch", "unlit_redstone_torch"}) ||
        endsWith(name, "_button")) {
        return remap3D(7u, kAttachment);
    }
    if (name == "lever") {
        const int face = aux & 7;
        if (face >= 1 && face <= 4) return remapY(7u, kAttachment);
        if (((rotateY_ / 90) & 1) != 0) {
            const int next = face == 0 ? 7 : face == 7 ? 0 : face == 5 ? 6 : face == 6 ? 5 : face;
            return static_cast<uint16_t>((aux & ~7u) | static_cast<uint16_t>(next));
        }
        return aux;
    }
    if (name == "rail" || endsWith(name, "_rail")) {
        const uint16_t mask = name == "rail" ? 15u : 7u;
        const int next = rotateRailShape(rotateY_, static_cast<int>(aux & mask));
        return static_cast<uint16_t>((aux & ~mask) | static_cast<uint16_t>(next));
    }
    if (name == "vine") {
        uint16_t sides = 0;
        for (int s = 0; s < 4; ++s) {
            if ((aux & (1u << s)) != 0) {
                const int next = findDirY(rotateY_, s, kHorizontal);
                if (next >= 0) sides |= static_cast<uint16_t>(1u << next);
            }
        }
        return static_cast<uint16_t>((aux & ~15u) | sides);
    }
    if (name == "glow_lichen" || name == "sculk_vein") {
        uint16_t sides = 0;
        for (int s = 0; s < 6; ++s) {
            if ((aux & (1u << s)) != 0) {
                const int next = findDir3D(*this, s, kSixWay);
                if (next >= 0) sides |= static_cast<uint16_t>(1u << next);
            }
        }
        return static_cast<uint16_t>((aux & ~63u) | sides);
    }
    if (name == "quartz_block") {
        if (aux == 2 || aux == 3 || aux == 4) {
            const int orig = aux == 2 ? 0 : (aux == 3 ? 1 : 2);
            const int next = remapAxis(*this, orig);
            return static_cast<uint16_t>(next == 0 ? 2 : (next == 1 ? 3 : 4));
        }
        const uint16_t hi = aux & 12u;
        if (hi == 0 || hi == 4 || hi == 8) {
            const int orig = hi == 0 ? 0 : (hi == 4 ? 1 : 2);
            const int next = remapAxis(*this, orig);
            return static_cast<uint16_t>((aux & ~12u) | static_cast<uint16_t>(next == 0 ? 0u : (next == 1 ? 4u : 8u)));
        }
        return aux;
    }
    if (oneOf(name, {"log", "log2", "wood", "hay_block", "bone_block", "purpur_block", "purpur_pillar"})) {
        const uint16_t hi = aux & 12u;
        if (hi == 0 || hi == 4 || hi == 8) {
            const int orig = hi == 0 ? 0 : (hi == 4 ? 1 : 2);
            const int next = remapAxis(*this, orig);
            return static_cast<uint16_t>((aux & ~12u) | static_cast<uint16_t>(next == 0 ? 0u : (next == 1 ? 4u : 8u)));
        }
        return aux;
    }
    if (endsWith(name, "_log") || endsWith(name, "_wood") || endsWith(name, "_hyphae") ||
        oneOf(name, {"crimson_stem", "warped_stem", "stripped_crimson_stem", "stripped_warped_stem",
                     "chain", "deepslate", "basalt", "polished_basalt",
                     "bamboo_block", "stripped_bamboo_block"})) {
        const uint16_t legacyAxis = aux & 12u;
        if (legacyAxis == 4 || legacyAxis == 8) {
            const int orig = legacyAxis == 4 ? 1 : 2;
            const int next = remapAxis(*this, orig);
            return static_cast<uint16_t>((aux & ~12u) | static_cast<uint16_t>(next == 0 ? 0u : (next == 1 ? 4u : 8u)));
        }
        const uint16_t lowAxis = aux & 3u;
        if (lowAxis <= 2) {
            const int next = remapAxis(*this, static_cast<int>(lowAxis));
            return static_cast<uint16_t>((aux & ~3u) | static_cast<uint16_t>(next));
        }
        return aux;
    }
    if (oneOf(name, {"brown_mushroom_block", "red_mushroom_block"})) {
        if (aux >= 1 && aux <= 9) {
            const int32_t x = static_cast<int32_t>((aux - 1) % 3) - 1;
            const int32_t z = static_cast<int32_t>((aux - 1) / 3) - 1;
            const std::array<int32_t, 3> rv = rotYVec({x, 0, z}, rotateY_);
            return static_cast<uint16_t>((rv[2] + 1) * 3 + (rv[0] + 1) + 1);
        }
        return aux;
    }
    if (name == "bed" || endsWith(name, "_bed") || endsWith(name, "fence_gate") ||
        endsWith(name, "glazed_terracotta") ||
        oneOf(name, {"pumpkin", "lit_pumpkin", "anvil", "chipped_anvil", "damaged_anvil",
                     "campfire", "soul_campfire", "repeater", "powered_repeater", "unpowered_repeater",
                     "comparator", "powered_comparator", "unpowered_comparator", "tripwire_hook",
                     "cocoa", "end_portal_frame", "lectern", "loom", "grindstone", "bell",
                     "beehive", "bee_nest", "chiseled_bookshelf", "decorated_pot", "big_dripleaf"})) {
        return remapY(3u, kHorizontal);
    }
    return aux;
}

} // namespace infinite::building
