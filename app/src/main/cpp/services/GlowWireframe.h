#pragma once

#include "core/Json.h"
#include "core/WorldGeometry.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace infinite::render {

enum class WireMode : uint8_t { Wire3D, Wire25D };

struct Box {
    std::array<double, 3> min;
    std::array<double, 3> max;
};

struct VoxelPos {
    int32_t x, y, z;
    bool operator==(const VoxelPos&) const = default;
};

struct ExposedFace {
    int32_t x, y, z;
    uint8_t dir;
};

struct MergedSegment {
    std::array<double, 6> points;
};

struct VoxelCluster {
    std::vector<ExposedFace> faces;
    std::vector<MergedSegment> wire3d;
};

const char* wireModeName(WireMode mode);
std::optional<WireMode> parseWireMode(std::string_view name);
void appendWireModeField(cJSON* fields, WireMode defaultMode);

void appendBox(const Box& box, WireMode mode, const std::array<float, 3>& cameraEye,
               uint32_t color, float width, std::vector<Primitive>& output);

std::vector<VoxelCluster> buildVoxelClusters(const std::vector<VoxelPos>& voxels);

void appendCluster(const VoxelCluster& cluster, WireMode mode, const std::array<float, 3>& cameraEye,
                   uint32_t color, float width, std::vector<Primitive>& output);

}
