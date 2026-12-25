#include "ChunkedProjection.h"
#include "BlockTransform.h"
#include <algorithm>

namespace infinite::building {
namespace {

constexpr int32_t chunkEdge = ChunkedBlueprint::subchunkEdge;
constexpr float mismatchInflation = 0.025f;
constexpr uint32_t kNormalOutlineRgba = 0x90F8F0E8u;
constexpr uint32_t kWrongBlockRgba = 0xF52024FFu;
constexpr uint32_t kWrongStateRgba = 0xF518AEFFu;

// Face order: 0:-Z(N), 1:+Z(S), 2:-X(W), 3:+X(E), 4:-Y(D), 5:+Y(U)
constexpr std::array<std::array<int32_t, 3>, 6> faceNormals{{{0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}}};
constexpr std::array<float, 6> faceShades{0.86f, 0.86f, 0.76f, 0.76f, 0.62f, 1.0f};
constexpr std::array<std::array<unsigned, 2>, 12> boxEdges{{{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}}};
constexpr std::array<uint8_t, 12> edgeFaceMask{
    0x11u, 0x21u, 0x12u, 0x22u,
    0x05u, 0x09u, 0x06u, 0x0Au,
    0x14u, 0x18u, 0x24u, 0x28u
};
constexpr uint8_t kFaceNorth = 1u << 0;
constexpr uint8_t kFaceSouth = 1u << 1;
constexpr uint8_t kFaceWest  = 1u << 2;
constexpr uint8_t kFaceEast  = 1u << 3;
constexpr uint8_t kFaceDown  = 1u << 4;
constexpr uint8_t kFaceUp    = 1u << 5;
constexpr uint8_t kAllFaces  = 0x3Fu;

bool isMismatch(MatchState state) {
    return state == MatchState::WrongBlock || state == MatchState::WrongState;
}

bool isFenceGateName(std::string_view name) {
    return name.find("fence_gate") != std::string_view::npos;
}

render::ProjectionQuad makeFaceQuad(size_t face, float bx, float by, float bz, const ShapeBox& box,
    uint32_t layer, const std::array<float, 4>& tint, uint32_t flags) {
    const float x0 = bx + box.min[0], y0 = by + box.min[1], z0 = bz + box.min[2];
    const float x1 = bx + box.max[0], y1 = by + box.max[1], z1 = bz + box.max[2];
    const float dx = box.max[0] - box.min[0];
    const float dy = box.max[1] - box.min[1];
    const float dz = box.max[2] - box.min[2];
    const float u0x = std::clamp(box.min[0], 0.0f, 1.0f), u1x = std::clamp(box.max[0], 0.0f, 1.0f);
    const float v0y = std::clamp(box.min[1], 0.0f, 1.0f), v1y = std::clamp(box.max[1], 0.0f, 1.0f);
    const float u0z = std::clamp(box.min[2], 0.0f, 1.0f), u1z = std::clamp(box.max[2], 0.0f, 1.0f);
    render::ProjectionQuad quad{};
    quad.tint = tint;
    quad.shade = faceShades[face];
    quad.layer = layer;
    quad.flags = flags;
    switch (face) {
    case 0:
        quad.origin = {x1, y0, z0};
        quad.axisU = {-dx, 0.0f, 0.0f};
        quad.axisV = {0.0f, dy, 0.0f};
        quad.uvRect = {1.0f - u1x, 1.0f - v1y, 1.0f - u0x, 1.0f - v0y};
        break;
    case 1:
        quad.origin = {x0, y0, z1};
        quad.axisU = {dx, 0.0f, 0.0f};
        quad.axisV = {0.0f, dy, 0.0f};
        quad.uvRect = {u0x, 1.0f - v1y, u1x, 1.0f - v0y};
        break;
    case 2:
        quad.origin = {x0, y0, z0};
        quad.axisU = {0.0f, 0.0f, dz};
        quad.axisV = {0.0f, dy, 0.0f};
        quad.uvRect = {u0z, 1.0f - v1y, u1z, 1.0f - v0y};
        break;
    case 3:
        quad.origin = {x1, y0, z1};
        quad.axisU = {0.0f, 0.0f, -dz};
        quad.axisV = {0.0f, dy, 0.0f};
        quad.uvRect = {1.0f - u1z, 1.0f - v1y, 1.0f - u0z, 1.0f - v0y};
        break;
    case 4:
        quad.origin = {x0, y0, z0};
        quad.axisU = {dx, 0.0f, 0.0f};
        quad.axisV = {0.0f, 0.0f, dz};
        quad.uvRect = {u0x, 1.0f - u1z, u1x, 1.0f - u0z};
        break;
    default:
        quad.origin = {x0, y1, z1};
        quad.axisU = {dx, 0.0f, 0.0f};
        quad.axisV = {0.0f, 0.0f, -dz};
        quad.uvRect = {u0x, u0z, u1x, u1z};
        break;
    }
    return quad;
}

render::ProjectionQuad makePlaneQuad(const std::array<float, 3>& origin, const std::array<float, 3>& axisU,
    const std::array<float, 3>& axisV, uint32_t layer, const std::array<float, 4>& tint, float shade,
    const std::array<float, 4>& uvRect = {0.0f, 0.0f, 1.0f, 1.0f}) {
    render::ProjectionQuad quad{};
    quad.origin = origin;
    quad.axisU = axisU;
    quad.axisV = axisV;
    quad.uvRect = uvRect;
    quad.tint = tint;
    quad.shade = shade;
    quad.layer = layer;
    quad.flags = 0u;
    return quad;
}

void emitChunkOutline(float bx, float by, float bz, const ShapeBox& box, uint8_t visibleFaceMask, uint32_t rgba,
    std::vector<render::ProjectionOutlineVertex>& out) {
    std::array<std::array<float, 3>, 8> v;
    for (size_t i = 0; i < 8; ++i) {
        v[i][0] = bx + ((i & 1U) ? box.max[0] : box.min[0]);
        v[i][1] = by + ((i & 2U) ? box.max[1] : box.min[1]);
        v[i][2] = bz + ((i & 4U) ? box.max[2] : box.min[2]);
    }
    for (size_t e = 0; e < 12; ++e) {
        if ((edgeFaceMask[e] & visibleFaceMask) == 0u) continue;
        out.push_back({v[boxEdges[e][0]], rgba});
        out.push_back({v[boxEdges[e][1]], rgba});
    }
}

struct MaterialSampler {
    const render::ProjectionTexturePack* textures = nullptr;
    const BlockTransform* xform = nullptr;
    size_t faceBase = 0;
    bool faceTable = false;
    std::array<float, 4> fallbackTint{1.0f, 1.0f, 1.0f, 1.0f};

    uint32_t rawLayer(size_t origFace) const {
        return faceTable ? textures->materialFaceLayers[faceBase + origFace] : 0u;
    }

    uint32_t layer(size_t rotFace) const {
        const size_t srcFace = xform != nullptr ? xform->inverseFace(static_cast<uint8_t>(rotFace)) : rotFace;
        return rawLayer(srcFace);
    }

    std::array<float, 4> tintFor(uint32_t lyr) const {
        return lyr > 0u ? std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f} : fallbackTint;
    }
};

render::ProjectionQuad makeTransformedPlane(float bx, float by, float bz, const BlockTransform& xform,
    const std::array<float, 3>& localOrigin, const std::array<float, 3>& axisU, const std::array<float, 3>& axisV,
    uint32_t layer, const std::array<float, 4>& tint, float shade) {
    const std::array<float, 3> o = xform.applyUnitPoint(localOrigin);
    return makePlaneQuad({bx + o[0], by + o[1], bz + o[2]}, xform.applyUnitVec(axisU), xform.applyUnitVec(axisV),
        layer, tint, shade);
}

void emitBox(float bx, float by, float bz, const ShapeBox& box, uint8_t visibleMask,
    const MaterialSampler& sampler, std::vector<render::ProjectionQuad>& dest,
    std::vector<render::ProjectionOutlineVertex>& outlines, bool emitOutline = true) {
    if (visibleMask == 0u) return;
    for (size_t face = 0; face < 6; ++face) {
        if ((visibleMask & (1u << face)) == 0u) continue;
        const uint32_t lyr = sampler.layer(face);
        dest.push_back(makeFaceQuad(face, bx, by, bz, box, lyr, sampler.tintFor(lyr), 0u));
    }
    if (emitOutline) emitChunkOutline(bx, by, bz, box, visibleMask, kNormalOutlineRgba, outlines);
}

void emitUniformBox(float bx, float by, float bz, const ShapeBox& box, uint8_t visibleMask,
    uint32_t lyr, const std::array<float, 4>& tint, std::vector<render::ProjectionQuad>& dest) {
    for (size_t face = 0; face < 6; ++face) {
        if ((visibleMask & (1u << face)) == 0u) continue;
        dest.push_back(makeFaceQuad(face, bx, by, bz, box, lyr, tint, 0u));
    }
}

void emitPaneConnected(float bx, float by, float bz, uint8_t connMask, bool sameDown, bool sameUp,
    const MaterialSampler& sampler, render::ProjectionChunkMesh& out) {
    constexpr float lo = 0.4375f, hi = 0.5625f;
    const uint8_t capMask = static_cast<uint8_t>((sameDown ? 0u : kFaceDown) | (sameUp ? 0u : kFaceUp));
    const bool n = (connMask & kFaceNorth) != 0u;
    const bool s = (connMask & kFaceSouth) != 0u;
    const bool w = (connMask & kFaceWest) != 0u;
    const bool e = (connMask & kFaceEast) != 0u;

    if (!n && !s) {
        const ShapeBox bar{{w ? 0.0f : lo, 0.0f, lo}, {e ? 1.0f : hi, 1.0f, hi}};
        const uint8_t mask = static_cast<uint8_t>(kFaceNorth | kFaceSouth | capMask |
            (w ? 0u : kFaceWest) | (e ? 0u : kFaceEast));
        emitBox(bx, by, bz, bar, mask, sampler, out.cutoutQuads, out.outlineVertices);
        return;
    }
    if (!w && !e) {
        const ShapeBox bar{{lo, 0.0f, n ? 0.0f : lo}, {hi, 1.0f, s ? 1.0f : hi}};
        const uint8_t mask = static_cast<uint8_t>(kFaceWest | kFaceEast | capMask |
            (n ? 0u : kFaceNorth) | (s ? 0u : kFaceSouth));
        emitBox(bx, by, bz, bar, mask, sampler, out.cutoutQuads, out.outlineVertices);
        return;
    }

    const uint8_t postMask = static_cast<uint8_t>((~connMask & 0x0Fu) | capMask);
    emitBox(bx, by, bz, {{lo, 0.0f, lo}, {hi, 1.0f, hi}}, postMask, sampler, out.cutoutQuads, out.outlineVertices, false);
    if (n) emitBox(bx, by, bz, {{lo, 0.0f, 0.0f}, {hi, 1.0f, lo}}, static_cast<uint8_t>(kFaceWest | kFaceEast | capMask), sampler, out.cutoutQuads, out.outlineVertices, false);
    if (s) emitBox(bx, by, bz, {{lo, 0.0f, hi}, {hi, 1.0f, 1.0f}}, static_cast<uint8_t>(kFaceWest | kFaceEast | capMask), sampler, out.cutoutQuads, out.outlineVertices, false);
    if (w) emitBox(bx, by, bz, {{0.0f, 0.0f, lo}, {lo, 1.0f, hi}}, static_cast<uint8_t>(kFaceNorth | kFaceSouth | capMask), sampler, out.cutoutQuads, out.outlineVertices, false);
    if (e) emitBox(bx, by, bz, {{hi, 0.0f, lo}, {1.0f, 1.0f, hi}}, static_cast<uint8_t>(kFaceNorth | kFaceSouth | capMask), sampler, out.cutoutQuads, out.outlineVertices, false);
}

void emitFenceConnected(float bx, float by, float bz, uint8_t connMask,
    const MaterialSampler& sampler, render::ProjectionChunkMesh& out) {
    emitBox(bx, by, bz, {{0.375f, 0.0f, 0.375f}, {0.625f, 1.0f, 0.625f}}, kAllFaces, sampler, out.solidQuads, out.outlineVertices);
    constexpr std::array<std::pair<float, float>, 2> railY{{{0.375f, 0.5625f}, {0.75f, 0.9375f}}};
    constexpr float lo = 0.4375f, hi = 0.5625f;
    for (const auto& [y0, y1] : railY) {
        if (connMask & kFaceNorth) emitBox(bx, by, bz, {{lo, y0, 0.0f}, {hi, y1, 0.375f}}, static_cast<uint8_t>(kAllFaces & ~(kFaceNorth | kFaceSouth)), sampler, out.solidQuads, out.outlineVertices, false);
        if (connMask & kFaceSouth) emitBox(bx, by, bz, {{lo, y0, 0.625f}, {hi, y1, 1.0f}}, static_cast<uint8_t>(kAllFaces & ~(kFaceNorth | kFaceSouth)), sampler, out.solidQuads, out.outlineVertices, false);
        if (connMask & kFaceWest)  emitBox(bx, by, bz, {{0.0f, y0, lo}, {0.375f, y1, hi}}, static_cast<uint8_t>(kAllFaces & ~(kFaceWest | kFaceEast)), sampler, out.solidQuads, out.outlineVertices, false);
        if (connMask & kFaceEast)  emitBox(bx, by, bz, {{0.625f, y0, lo}, {1.0f, y1, hi}}, static_cast<uint8_t>(kAllFaces & ~(kFaceWest | kFaceEast)), sampler, out.solidQuads, out.outlineVertices, false);
    }
}

void emitWallConnected(float bx, float by, float bz, uint8_t connMask, bool hasAbove,
    const MaterialSampler& sampler, render::ProjectionChunkMesh& out) {
    constexpr float lo = 0.3125f, hi = 0.6875f, wallH = 0.875f;
    const bool n = (connMask & kFaceNorth) != 0u;
    const bool s = (connMask & kFaceSouth) != 0u;
    const bool w = (connMask & kFaceWest) != 0u;
    const bool e = (connMask & kFaceEast) != 0u;
    if (!hasAbove && w && e && !n && !s) {
        emitBox(bx, by, bz, {{0.0f, 0.0f, lo}, {1.0f, wallH, hi}}, static_cast<uint8_t>(kAllFaces & ~(kFaceWest | kFaceEast)), sampler, out.solidQuads, out.outlineVertices);
        return;
    }
    if (!hasAbove && n && s && !w && !e) {
        emitBox(bx, by, bz, {{lo, 0.0f, 0.0f}, {hi, wallH, 1.0f}}, static_cast<uint8_t>(kAllFaces & ~(kFaceNorth | kFaceSouth)), sampler, out.solidQuads, out.outlineVertices);
        return;
    }
    emitBox(bx, by, bz, {{0.25f, 0.0f, 0.25f}, {0.75f, 1.0f, 0.75f}}, kAllFaces, sampler, out.solidQuads, out.outlineVertices);
    if (n) emitBox(bx, by, bz, {{lo, 0.0f, 0.0f}, {hi, wallH, 0.25f}}, static_cast<uint8_t>(kAllFaces & ~(kFaceNorth | kFaceSouth)), sampler, out.solidQuads, out.outlineVertices, false);
    if (s) emitBox(bx, by, bz, {{lo, 0.0f, 0.75f}, {hi, wallH, 1.0f}}, static_cast<uint8_t>(kAllFaces & ~(kFaceNorth | kFaceSouth)), sampler, out.solidQuads, out.outlineVertices, false);
    if (w) emitBox(bx, by, bz, {{0.0f, 0.0f, lo}, {0.25f, wallH, hi}}, static_cast<uint8_t>(kAllFaces & ~(kFaceWest | kFaceEast)), sampler, out.solidQuads, out.outlineVertices, false);
    if (e) emitBox(bx, by, bz, {{0.75f, 0.0f, lo}, {1.0f, wallH, hi}}, static_cast<uint8_t>(kAllFaces & ~(kFaceWest | kFaceEast)), sampler, out.solidQuads, out.outlineVertices, false);
}

void emitTripwire(float bx, float by, float bz, uint8_t connMask,
    const MaterialSampler& sampler, std::vector<render::ProjectionQuad>& dest) {
    const uint32_t lyr = sampler.rawLayer(0);
    const std::array<float, 4> tint = lyr > 0u ? std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f} : std::array<float, 4>{0.92f, 0.92f, 0.92f, 1.0f};
    constexpr float y = 0.09375f;
    constexpr float halfW = 0.0625f;
    constexpr float stripV = 0.25f;
    const bool n = (connMask & kFaceNorth) != 0u;
    const bool s = (connMask & kFaceSouth) != 0u;
    const bool w = (connMask & kFaceWest) != 0u;
    const bool e = (connMask & kFaceEast) != 0u;

    if (n || s || (!w && !e)) {
        const float z0 = n ? 0.0f : (s ? 0.5f - halfW : 0.125f);
        const float z1 = s ? 1.0f : (n ? 0.5f + halfW : 0.875f);
        const float len = z1 - z0;
        dest.push_back(makePlaneQuad({bx + 0.5f - halfW, by + y, bz + z0},
            {0.0f, 0.0f, len}, {halfW * 2.0f, 0.0f, 0.0f}, lyr, tint, 0.96f, {0.0f, 0.0f, len, stripV}));
    }
    if (w || e || (!n && !s)) {
        const float x0 = w ? 0.0f : (e ? 0.5f - halfW : 0.125f);
        const float x1 = e ? 1.0f : (w ? 0.5f + halfW : 0.875f);
        const float len = x1 - x0;
        dest.push_back(makePlaneQuad({bx + x0, by + y, bz + 0.5f + halfW},
            {len, 0.0f, 0.0f}, {0.0f, 0.0f, -halfW * 2.0f}, lyr, tint, 0.96f, {0.0f, 0.0f, len, stripV}));
    }
}

void emitTripwireHook(float bx, float by, float bz, uint8_t direction,
    const MaterialSampler& sampler, render::ProjectionChunkMesh& out) {
    const uint32_t hookLayer = sampler.rawLayer(0);
    const uint32_t baseLayer = sampler.rawLayer(4);
    const std::array<float, 4> hookTint = sampler.tintFor(hookLayer);
    const std::array<float, 4> baseTint = baseLayer > 0u ? std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f} : std::array<float, 4>{0.68f, 0.54f, 0.35f, 1.0f};
    // direction: 0=south(north wall z=0), 1=west(east wall x=1), 2=north(south wall z=1), 3=east(west wall x=0)
    ShapeBox plate{};
    std::array<float, 3> origin{}, axisU{}, axisV{};
    switch (direction & 0x03U) {
    case 0: // protruding +Z from north wall
        plate = {{0.375f, 0.0625f, 0.0f}, {0.625f, 0.5625f, 0.125f}};
        origin = {bx + 0.25f, by + 0.12f, bz + 0.12f};
        axisU = {0.50f, 0.0f, 0.0f};
        axisV = {0.0f, 0.34f, 0.38f};
        break;
    case 1: // protruding -X from east wall
        plate = {{0.875f, 0.0625f, 0.375f}, {1.0f, 0.5625f, 0.625f}};
        origin = {bx + 0.88f, by + 0.12f, bz + 0.25f};
        axisU = {0.0f, 0.0f, 0.50f};
        axisV = {-0.38f, 0.34f, 0.0f};
        break;
    case 2: // protruding -Z from south wall
        plate = {{0.375f, 0.0625f, 0.875f}, {0.625f, 0.5625f, 1.0f}};
        origin = {bx + 0.75f, by + 0.12f, bz + 0.88f};
        axisU = {-0.50f, 0.0f, 0.0f};
        axisV = {0.0f, 0.34f, -0.38f};
        break;
    default: // protruding +X from west wall
        plate = {{0.0f, 0.0625f, 0.375f}, {0.125f, 0.5625f, 0.625f}};
        origin = {bx + 0.12f, by + 0.12f, bz + 0.75f};
        axisU = {0.0f, 0.0f, -0.50f};
        axisV = {0.38f, 0.34f, 0.0f};
        break;
    }
    emitUniformBox(bx, by, bz, plate, kAllFaces, baseLayer, baseTint, out.solidQuads);
    out.cutoutQuads.push_back(makePlaneQuad(origin, axisU, axisV, hookLayer, hookTint, 0.94f));
}

uint16_t neighborFaceSliceIndex(size_t face, int32_t nx, int32_t ny, int32_t nz) {
    switch (face) {
    case 0: case 1: return static_cast<uint16_t>((ny << 4) | nx);
    case 2: case 3: return static_cast<uint16_t>((ny << 4) | nz);
    default: return static_cast<uint16_t>((nz << 4) | nx);
    }
}

void fillNeighborMismatchSlice(size_t face, const std::array<MatchState, 4096>& matches,
    std::array<uint64_t, 4>& bits) {
    bits.fill(0ULL);
    for (int32_t a = 0; a < 16; ++a) {
        for (int32_t b = 0; b < 16; ++b) {
            int32_t x = 0, y = 0, z = 0;
            switch (face) {
            case 0: x = b; y = a; z = 15; break;
            case 1: x = b; y = a; z = 0; break;
            case 2: x = 15; y = a; z = b; break;
            case 3: x = 0; y = a; z = b; break;
            case 4: x = b; y = 15; z = a; break;
            default: x = b; y = 0; z = a; break;
            }
            const uint16_t localIdx = ChunkedBlueprint::coordsToLocal(x, y, z);
            if (isMismatch(matches[localIdx])) {
                const uint16_t slot = static_cast<uint16_t>((a << 4) | b);
                bits[slot >> 6] |= (1ULL << (slot & 63u));
            }
        }
    }
}

bool testSliceBit(const std::array<uint64_t, 4>& bits, uint16_t slot) {
    return (bits[slot >> 6] & (1ULL << (slot & 63u))) != 0ULL;
}

} // namespace

bool ChunkedProjection::buildChunkMesh(uint32_t dirIndex, Document::Position origin,
    const ProjectionSettings& settings, const render::ProjectionTexturePack* textures,
    render::ProjectionChunkMesh& out, uint32_t& outMatchVersion) {
    out.solidQuads.clear();
    out.cutoutQuads.clear();
    out.mismatchQuads.clear();
    out.outlineVertices.clear();

    std::shared_ptr<const SubchunkData> center;
    std::array<MatchState, 4096> localMatches{};
    std::array<std::shared_ptr<const SubchunkData>, 6> neighbors{};
    std::array<std::array<uint64_t, 4>, 6> neighborMismatch{};
    {
        std::lock_guard lock(mutex_);
        const auto it = resident_.find(dirIndex);
        if (it == resident_.end()) return false;
        touchLruLocked(it->second);
        center = it->second.data;
        localMatches = it->second.matches;
        outMatchVersion = it->second.matchVersion;
        for (size_t face = 0; face < 6; ++face) {
            const std::optional<uint32_t> nDir = blueprint_->findChunk(
                center->coord[0] + faceNormals[face][0],
                center->coord[1] + faceNormals[face][1],
                center->coord[2] + faceNormals[face][2]);
            if (!nDir) continue;
            const auto nit = resident_.find(*nDir);
            if (nit == resident_.end()) continue;
            neighbors[face] = nit->second.data;
            fillNeighborMismatchSlice(face, nit->second.matches, neighborMismatch[face]);
        }
    }

    const BlockTransform xform(settings.rotateX, settings.rotateY, blueprint_->minimum(), blueprint_->maximum());
    const Document::Position effOrigin = xform.effectiveOrigin(origin);
    const std::array<int32_t, 3> rotChunkCoord = xform.applyCoord(center->coord);
    const auto& palette = blueprint_->palette();
    const int64_t bottom = int64_t{origin[1]} + xform.anchoredMin()[1];
    const int64_t baseWorldY = int64_t{effOrigin[1]} + int64_t{rotChunkCoord[1]} * chunkEdge;
    const bool hasTex = textures != nullptr && textures->layerCount > 1;
    const bool layered = settings.mode != ProjectionSettings::Mode::All;

    // Returns 1-based palette ID of neighbor cell along original face if present and not mismatched, else 0.
    const auto neighborPaletteId = [&](int32_t lx, int32_t ly, int32_t lz, size_t origFace, int64_t cellWorldY) -> uint32_t {
        const int32_t tx = lx + faceNormals[origFace][0];
        const int32_t ty = ly + faceNormals[origFace][1];
        const int32_t tz = lz + faceNormals[origFace][2];
        const size_t rotFace = xform.mapFace(static_cast<uint8_t>(origFace));
        if (layered && !settings.layer(cellWorldY + faceNormals[rotFace][1], bottom)) return 0u;
        if (((tx | ty | tz) & ~15) == 0) {
            const uint16_t nIdx = ChunkedBlueprint::coordsToLocal(tx, ty, tz);
            if (isMismatch(localMatches[nIdx])) return 0u;
            return center->grid[nIdx];
        }
        if (!neighbors[origFace]) return 0u;
        const int32_t wx = tx & 15, wy = ty & 15, wz = tz & 15;
        const uint16_t nIdx = ChunkedBlueprint::coordsToLocal(wx, wy, wz);
        const uint32_t nPal = neighbors[origFace]->grid[nIdx];
        if (nPal == 0u || testSliceBit(neighborMismatch[origFace], neighborFaceSliceIndex(origFace, wx, wy, wz))) return 0u;
        return nPal;
    };

    const auto neighborEntry = [&](int32_t lx, int32_t ly, int32_t lz, size_t origFace, int64_t cellWorldY)
        -> const ChunkedBlueprint::PaletteEntry* {
        const uint32_t nPal = neighborPaletteId(lx, ly, lz, origFace, cellWorldY);
        return nPal != 0u ? &palette[nPal - 1u] : nullptr;
    };

    const auto horizontalConnections = [&](int32_t lx, int32_t ly, int32_t lz, int64_t cellWorldY,
        ConnectKind kind) -> uint8_t {
        uint8_t mask = 0u;
        for (size_t rotFace = 0; rotFace < 4; ++rotFace) {
            const size_t origFace = xform.inverseFace(static_cast<uint8_t>(rotFace));
            const ChunkedBlueprint::PaletteEntry* nb = neighborEntry(lx, ly, lz, origFace, cellWorldY);
            if (nb == nullptr) continue;
            bool ok = false;
            switch (kind) {
            case ConnectKind::Pane:
                ok = nb->shape.opaqueCube || nb->shape.connect == ConnectKind::Pane || nb->shape.connect == ConnectKind::Wall;
                break;
            case ConnectKind::Fence:
                ok = nb->shape.opaqueCube || nb->shape.connect == ConnectKind::Fence || isFenceGateName(nb->canonical.name);
                break;
            case ConnectKind::Wall:
                ok = nb->shape.opaqueCube || nb->shape.connect == ConnectKind::Wall ||
                    nb->shape.connect == ConnectKind::Pane || isFenceGateName(nb->canonical.name);
                break;
            case ConnectKind::Tripwire:
                ok = nb->shape.kind == ShapeKind::Tripwire || nb->shape.kind == ShapeKind::TripwireHook;
                break;
            case ConnectKind::None:
                break;
            }
            if (ok) mask |= static_cast<uint8_t>(1u << rotFace);
        }
        return mask;
    };

    for (uint16_t localIdx : center->nonAirIndices) {
        const int32_t lx = localIdx & 15;
        const int32_t ly = (localIdx >> 8) & 15;
        const int32_t lz = (localIdx >> 4) & 15;
        const std::array<int32_t, 3> rlc = xform.applyLocal({lx, ly, lz});
        const int64_t worldY = baseWorldY + rlc[1];
        if (layered && !settings.layer(worldY, bottom)) continue;

        const MatchState state = localMatches[localIdx];
        if (state == MatchState::Exact) continue;

        const float bx = static_cast<float>(rlc[0]);
        const float by = static_cast<float>(rlc[1]);
        const float bz = static_cast<float>(rlc[2]);

        if (isMismatch(state)) {
            const ShapeBox inflated{{-mismatchInflation, -mismatchInflation, -mismatchInflation},
                {1.0f + mismatchInflation, 1.0f + mismatchInflation, 1.0f + mismatchInflation}};
            const std::array<float, 4> tint = state == MatchState::WrongBlock
                ? std::array<float, 4>{0.96f, 0.14f, 0.12f, 1.0f}
                : std::array<float, 4>{1.0f, 0.68f, 0.08f, 1.0f};
            for (size_t face = 0; face < 6; ++face)
                out.mismatchQuads.push_back(makeFaceQuad(face, bx, by, bz, inflated, 0u, tint, 1u));
            emitChunkOutline(bx, by, bz, inflated, kAllFaces,
                state == MatchState::WrongBlock ? kWrongBlockRgba : kWrongStateRgba, out.outlineVertices);
            continue;
        }

        const uint32_t matIdx = center->grid[localIdx] - 1u;
        const ChunkedBlueprint::PaletteEntry& material = palette[matIdx];
        const size_t faceBase = static_cast<size_t>(matIdx) * 6U;
        const bool faceTable = hasTex && faceBase + 6U <= textures->materialFaceLayers.size();
        const MaterialSampler sampler{textures, &xform, faceBase, faceTable, material.fallbackTint};

        if (material.shape.kind == ShapeKind::Cross) {
            uint32_t layer = sampler.rawLayer(0);
            uint32_t overlay = sampler.rawLayer(5);
            if (material.shape.doublePlantUpperLegacy && hasTex) {
                const uint32_t belowPal = neighborPaletteId(lx, ly, lz, 4, worldY);
                if (belowPal != 0u && palette[belowPal - 1u].shape.kind == ShapeKind::Cross) {
                    const size_t belowBase = static_cast<size_t>(belowPal - 1u) * 6U;
                    if (belowBase + 6U <= textures->materialFaceLayers.size()) {
                        layer = textures->materialFaceLayers[belowBase + 1U];
                        overlay = textures->materialFaceLayers[belowBase + 2U];
                    }
                }
            }
            const std::array<float, 4> tint = sampler.tintFor(layer);
            const float h = material.shape.boxes[0].max[1];
            out.cutoutQuads.push_back(makeTransformedPlane(bx, by, bz, xform, {0.15f, 0.0f, 0.15f}, {0.70f, 0.0f, 0.70f}, {0.0f, h, 0.0f}, layer, tint, 0.94f));
            out.cutoutQuads.push_back(makeTransformedPlane(bx, by, bz, xform, {0.15f, 0.0f, 0.85f}, {0.70f, 0.0f, -0.70f}, {0.0f, h, 0.0f}, layer, tint, 0.88f));
            if (overlay > 0u && overlay != layer) {
                out.cutoutQuads.push_back(makeTransformedPlane(bx, by, bz, xform, {0.58f, 0.05f, 0.08f},
                    {0.0f, 0.0f, 0.84f}, {-0.18f, 0.90f, 0.0f}, overlay, {1.0f, 1.0f, 1.0f, 1.0f}, 1.0f));
            }
            continue;
        }
        if (material.shape.kind == ShapeKind::Hash) {
            const uint32_t layer = sampler.rawLayer(0);
            const std::array<float, 4> tint = sampler.tintFor(layer);
            const float h = material.shape.boxes[0].max[1];
            out.cutoutQuads.push_back(makeTransformedPlane(bx, by, bz, xform, {0.25f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, h, 0.0f}, layer, tint, 0.90f));
            out.cutoutQuads.push_back(makeTransformedPlane(bx, by, bz, xform, {0.75f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, h, 0.0f}, layer, tint, 0.90f));
            out.cutoutQuads.push_back(makeTransformedPlane(bx, by, bz, xform, {0.0f, 0.0f, 0.25f}, {1.0f, 0.0f, 0.0f}, {0.0f, h, 0.0f}, layer, tint, 0.94f));
            out.cutoutQuads.push_back(makeTransformedPlane(bx, by, bz, xform, {0.0f, 0.0f, 0.75f}, {1.0f, 0.0f, 0.0f}, {0.0f, h, 0.0f}, layer, tint, 0.94f));
            continue;
        }
        if (material.shape.kind == ShapeKind::FlatFloor) {
            const uint32_t layer = sampler.rawLayer(5);
            out.cutoutQuads.push_back(makeTransformedPlane(bx, by, bz, xform, {0.0f, 0.04f, 1.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, layer, sampler.tintFor(layer), 1.0f));
            continue;
        }
        if (material.shape.kind == ShapeKind::Tripwire) {
            const uint8_t connMask = horizontalConnections(lx, ly, lz, worldY, ConnectKind::Tripwire);
            emitTripwire(bx, by, bz, connMask, sampler, out.cutoutQuads);
            continue;
        }
        if (material.shape.kind == ShapeKind::TripwireHook) {
            emitTripwireHook(bx, by, bz, xform.rotateHorizontalDir(material.shape.direction), sampler, out);
            continue;
        }

        if (material.shape.connect == ConnectKind::Pane) {
            const uint8_t connMask = horizontalConnections(lx, ly, lz, worldY, ConnectKind::Pane);
            const ChunkedBlueprint::PaletteEntry* downNb = neighborEntry(lx, ly, lz, xform.inverseFace(4), worldY);
            const ChunkedBlueprint::PaletteEntry* upNb = neighborEntry(lx, ly, lz, xform.inverseFace(5), worldY);
            const bool sameDown = downNb != nullptr && downNb->shape.connect == ConnectKind::Pane &&
                downNb->canonical.name == material.canonical.name;
            const bool sameUp = upNb != nullptr && upNb->shape.connect == ConnectKind::Pane &&
                upNb->canonical.name == material.canonical.name;
            emitPaneConnected(bx, by, bz, connMask, sameDown, sameUp, sampler, out);
            continue;
        }
        if (material.shape.connect == ConnectKind::Fence) {
            const uint8_t connMask = horizontalConnections(lx, ly, lz, worldY, ConnectKind::Fence);
            emitFenceConnected(bx, by, bz, connMask, sampler, out);
            continue;
        }
        if (material.shape.connect == ConnectKind::Wall) {
            const uint8_t connMask = horizontalConnections(lx, ly, lz, worldY, ConnectKind::Wall);
            const bool hasAbove = neighborEntry(lx, ly, lz, xform.inverseFace(5), worldY) != nullptr;
            emitWallConnected(bx, by, bz, connMask, hasAbove, sampler, out);
            continue;
        }

        uint8_t visibleMask = kAllFaces;
        if (material.shape.opaqueCube && material.shape.count == 1) {
            visibleMask = 0u;
            for (size_t rotFace = 0; rotFace < 6; ++rotFace) {
                const ChunkedBlueprint::PaletteEntry* nb = neighborEntry(lx, ly, lz, xform.inverseFace(static_cast<uint8_t>(rotFace)), worldY);
                if (nb == nullptr || !nb->shape.opaqueCube) visibleMask |= static_cast<uint8_t>(1u << rotFace);
            }
        } else if (material.shape.translucent && material.shape.count == 1) {
            visibleMask = 0u;
            for (size_t rotFace = 0; rotFace < 6; ++rotFace) {
                const ChunkedBlueprint::PaletteEntry* nb = neighborEntry(lx, ly, lz, xform.inverseFace(static_cast<uint8_t>(rotFace)), worldY);
                const bool culled = nb != nullptr && (nb->shape.opaqueCube ||
                    (nb->shape.translucent && nb->canonical.name == material.canonical.name));
                if (!culled) visibleMask |= static_cast<uint8_t>(1u << rotFace);
            }
        }
        if (visibleMask == 0u) continue;

        std::vector<render::ProjectionQuad>& dest = material.shape.cutout ? out.cutoutQuads : out.solidQuads;
        for (uint8_t boxIdx = 0; boxIdx < material.shape.count; ++boxIdx) {
            emitBox(bx, by, bz, xform.rotateBox(material.shape.boxes[boxIdx]), visibleMask, sampler, dest, out.outlineVertices);
        }
    }
    return true;
}

}