#pragma once

#include "Document.h"
#include "ProjectionShapes.h"
#include <array>
#include <cstdint>
#include <string_view>

namespace infinite::building {

class BlockTransform {
public:
    BlockTransform() = default;
    BlockTransform(int rotateX, int rotateY, Document::Position origMin, Document::Position origMax);

    static bool validAngle(int angle) noexcept {
        return angle == 0 || angle == 90 || angle == 180 || angle == 270;
    }

    bool identity() const noexcept { return rotateX_ == 0 && rotateY_ == 0; }
    int rotateX() const noexcept { return rotateX_; }
    int rotateY() const noexcept { return rotateY_; }

    Document::Position anchorDelta() const noexcept { return anchorDelta_; }
    Document::Position transformedMin() const noexcept { return transformedMin_; }
    Document::Position transformedMax() const noexcept { return transformedMax_; }
    Document::Position anchoredMin() const noexcept { return anchoredMin_; }
    Document::Position anchoredMax() const noexcept { return anchoredMax_; }

    Document::Position effectiveOrigin(Document::Position origin) const noexcept {
        return {origin[0] + anchorDelta_[0], origin[1] + anchorDelta_[1], origin[2] + anchorDelta_[2]};
    }

    // Bijective O(1) discrete voxel & subchunk coordinate transforms (R_y * R_x with neg(v) = -v - 1).
    std::array<int32_t, 3> applyCoord(std::array<int32_t, 3> coord) const noexcept;
    std::array<int32_t, 3> inverseCoord(std::array<int32_t, 3> coord) const noexcept;

    // Bijective O(1) local [0..15]^3 coordinate transforms within a 16x16x16 subchunk.
    std::array<int32_t, 3> applyLocal(std::array<int32_t, 3> local) const noexcept;
    std::array<int32_t, 3> inverseLocal(std::array<int32_t, 3> local) const noexcept;

    // Direction vector transforms (no offset, pure R_y * R_x).
    std::array<int32_t, 3> applyVec(std::array<int32_t, 3> v) const noexcept;
    std::array<float, 3> applyUnitPoint(std::array<float, 3> p) const noexcept;
    std::array<float, 3> applyUnitVec(std::array<float, 3> v) const noexcept;

    // Face index mapping: 0:-Z(N), 1:+Z(S), 2:-X(W), 3:+X(E), 4:-Y(D), 5:+Y(U).
    uint8_t mapFace(uint8_t origFace) const noexcept { return faceMap_[origFace]; }
    uint8_t inverseFace(uint8_t rotFace) const noexcept { return invFaceMap_[rotFace]; }

    ShapeBox rotateBox(const ShapeBox& box) const noexcept;
    uint8_t rotateHorizontalDir(uint8_t dir) const noexcept;

    // Rotates Bedrock command aux value for directional / pillar / stair / slab / trapdoor blocks.
    uint16_t rotateAux(std::string_view bedrockId, uint16_t aux) const noexcept;

private:
    int rotateX_ = 0;
    int rotateY_ = 0;
    Document::Position anchorDelta_{0, 0, 0};
    Document::Position transformedMin_{0, 0, 0};
    Document::Position transformedMax_{0, 0, 0};
    Document::Position anchoredMin_{0, 0, 0};
    Document::Position anchoredMax_{0, 0, 0};
    std::array<uint8_t, 6> faceMap_{0, 1, 2, 3, 4, 5};
    std::array<uint8_t, 6> invFaceMap_{0, 1, 2, 3, 4, 5};
};

} // namespace infinite::building
