#include "GlowWireframe.h"
#include <algorithm>
#include <cassert>
#include <queue>
#include <unordered_map>
#include <unordered_set>

namespace infinite::render {
namespace {

constexpr const char* wireModeNames[] = {"3d", "2.5d"};
constexpr const char* wireModeLabels[] = {
    "3D 完整外发光线框",
    "2.5D 可见面外发光线框"
};
static_assert(std::size(wireModeNames) == std::size(wireModeLabels));

constexpr size_t cornerCount = 8;
constexpr size_t edgeCount = 12;
constexpr size_t faceCount = 6;

constexpr std::array<std::array<uint8_t, 2>, edgeCount> cubeEdges{{
    {{0, 1}}, {{0, 2}}, {{0, 4}}, {{1, 3}}, {{1, 5}}, {{2, 3}},
    {{2, 6}}, {{3, 7}}, {{4, 5}}, {{4, 6}}, {{5, 7}}, {{6, 7}}
}};

constexpr std::array<std::array<int8_t, 3>, faceCount> faceNormals{{
    {{-1, 0, 0}}, {{1, 0, 0}}, {{0, -1, 0}}, {{0, 1, 0}}, {{0, 0, -1}}, {{0, 0, 1}}
}};

constexpr std::array<std::array<uint8_t, 4>, faceCount> boxFaceEdges{{
    {{1, 2, 6, 9}},
    {{3, 4, 7, 10}},
    {{0, 2, 4, 8}},
    {{5, 6, 7, 11}},
    {{0, 1, 3, 5}},
    {{8, 9, 10, 11}}
}};

struct VoxelHash {
    size_t operator()(const VoxelPos& p) const noexcept {
        uint64_t h = static_cast<uint64_t>(static_cast<uint32_t>(p.x)) * 0x9e3779b185ebca87ULL;
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(p.y)) * 0xc2b2ae3d27d4eb4fULL;
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(p.z)) * 0x165667b19e3779f9ULL;
        return static_cast<size_t>(h ^ (h >> 32));
    }
};

struct UnitEdgeKey {
    uint8_t axis;
    int32_t a, b, start;
    bool operator==(const UnitEdgeKey&) const = default;
};

struct UnitEdgeHash {
    size_t operator()(const UnitEdgeKey& k) const noexcept {
        uint64_t h = static_cast<uint64_t>(k.axis) * 0x9e3779b185ebca87ULL;
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(k.a)) * 0xc2b2ae3d27d4eb4fULL;
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(k.b)) * 0x165667b19e3779f9ULL;
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(k.start)) * 0x27d4eb2f165667c5ULL;
        return static_cast<size_t>(h ^ (h >> 32));
    }
};

struct LineGroupKey {
    uint8_t axis;
    int32_t a, b;
    bool operator==(const LineGroupKey&) const = default;
};

struct LineGroupHash {
    size_t operator()(const LineGroupKey& k) const noexcept {
        uint64_t h = static_cast<uint64_t>(k.axis) * 0x9e3779b185ebca87ULL;
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(k.a)) * 0xc2b2ae3d27d4eb4fULL;
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(k.b)) * 0x165667b19e3779f9ULL;
        return static_cast<size_t>(h ^ (h >> 32));
    }
};

bool faceVisible(double cx, double cy, double cz, uint8_t dir, const std::array<float, 3>& eye) {
    const std::array<int8_t, 3>& n = faceNormals[dir];
    const double dot = (cx - eye[0]) * n[0] + (cy - eye[1]) * n[1] + (cz - eye[2]) * n[2];
    return dot < 0.0;
}

std::array<UnitEdgeKey, 4> faceUnitEdges(const ExposedFace& face) {
    const int32_t x = face.x;
    const int32_t y = face.y;
    const int32_t z = face.z;
    switch (face.dir) {
    case 0:
        return {{{1, x, z, y}, {1, x, z + 1, y}, {2, x, y, z}, {2, x, y + 1, z}}};
    case 1:
        return {{{1, x + 1, z, y}, {1, x + 1, z + 1, y}, {2, x + 1, y, z}, {2, x + 1, y + 1, z}}};
    case 2:
        return {{{0, y, z, x}, {0, y, z + 1, x}, {2, x, y, z}, {2, x + 1, y, z}}};
    case 3:
        return {{{0, y + 1, z, x}, {0, y + 1, z + 1, x}, {2, x, y + 1, z}, {2, x + 1, y + 1, z}}};
    case 4:
        return {{{0, y, z, x}, {0, y + 1, z, x}, {1, x, z, y}, {1, x + 1, z, y}}};
    case 5:
        return {{{0, y, z + 1, x}, {0, y + 1, z + 1, x}, {1, x, z + 1, y}, {1, x + 1, z + 1, y}}};
    default:
        assert(false);
        return {};
    }
}

MergedSegment makeSegment(uint8_t axis, int32_t a, int32_t b, int32_t start, int32_t end) {
    if (axis == 0) return {{double(start), double(a), double(b), double(end), double(a), double(b)}};
    if (axis == 1) return {{double(a), double(start), double(b), double(a), double(end), double(b)}};
    return {{double(a), double(b), double(start), double(a), double(b), double(end)}};
}

std::vector<MergedSegment> extractMergedEdges(const std::vector<ExposedFace>& faces, WireMode mode,
                                              const std::array<float, 3>& cameraEye) {
    // Parity bitmask per face normal cancels coplanar same-normal seams while retaining silhouette and crease edges once.
    std::unordered_map<UnitEdgeKey, uint8_t, UnitEdgeHash> edgeMasks;
    edgeMasks.reserve(faces.size() * 2);

    for (const ExposedFace& face : faces) {
        if (mode == WireMode::Wire25D) {
            const std::array<int8_t, 3>& n = faceNormals[face.dir];
            const double cx = face.x + 0.5 + n[0] * 0.5;
            const double cy = face.y + 0.5 + n[1] * 0.5;
            const double cz = face.z + 0.5 + n[2] * 0.5;
            if (!faceVisible(cx, cy, cz, face.dir, cameraEye)) continue;
        }
        const uint8_t bit = static_cast<uint8_t>(1u << face.dir);
        for (const UnitEdgeKey& key : faceUnitEdges(face)) {
            edgeMasks[key] ^= bit;
        }
    }

    std::unordered_map<LineGroupKey, std::vector<int32_t>, LineGroupHash> groups;
    for (const auto& [key, mask] : edgeMasks) {
        if (mask == 0) continue;
        groups[{key.axis, key.a, key.b}].push_back(key.start);
    }

    std::vector<MergedSegment> segments;
    segments.reserve(groups.size());
    for (auto& [group, starts] : groups) {
        std::sort(starts.begin(), starts.end());
        int32_t runStart = starts[0];
        int32_t runEnd = runStart + 1;
        for (size_t index = 1; index < starts.size(); ++index) {
            if (starts[index] == runEnd) {
                ++runEnd;
            } else {
                segments.push_back(makeSegment(group.axis, group.a, group.b, runStart, runEnd));
                runStart = starts[index];
                runEnd = runStart + 1;
            }
        }
        segments.push_back(makeSegment(group.axis, group.a, group.b, runStart, runEnd));
    }
    return segments;
}

} // namespace

const char* wireModeName(WireMode mode) {
    return wireModeNames[static_cast<size_t>(mode)];
}

std::optional<WireMode> parseWireMode(std::string_view name) {
    for (size_t index = 0; index < std::size(wireModeNames); ++index) {
        if (name == wireModeNames[index]) return static_cast<WireMode>(index);
    }
    return std::nullopt;
}

void appendWireModeField(cJSON* fields, WireMode defaultMode) {
    cJSON* field = cJSON_CreateObject();
    cJSON_AddItemToArray(fields, field);
    setString(field, "key", "wireMode");
    setString(field, "label", "边框模式");
    setString(field, "type", "choice");
    setString(field, "default", wireModeName(defaultMode));
    cJSON* choices = cJSON_AddArrayToObject(field, "choices");
    for (size_t index = 0; index < std::size(wireModeNames); ++index) {
        cJSON* option = cJSON_CreateObject();
        cJSON_AddItemToArray(choices, option);
        setString(option, "value", wireModeNames[index]);
        setString(option, "label", wireModeLabels[index]);
    }
}

void appendBox(const Box& box, WireMode mode, const std::array<float, 3>& cameraEye,
               uint32_t color, float width, std::vector<Primitive>& output) {
    const double x0 = box.min[0], y0 = box.min[1], z0 = box.min[2];
    const double x1 = box.max[0], y1 = box.max[1], z1 = box.max[2];
    const std::array<std::array<double, 3>, cornerCount> corners{{
        {{x0, y0, z0}}, {{x1, y0, z0}}, {{x0, y1, z0}}, {{x1, y1, z0}},
        {{x0, y0, z1}}, {{x1, y0, z1}}, {{x0, y1, z1}}, {{x1, y1, z1}}
    }};

    uint16_t edgeMask = 0x0fff;
    if (mode == WireMode::Wire25D) {
        edgeMask = 0;
        const double xm = (x0 + x1) * 0.5;
        const double ym = (y0 + y1) * 0.5;
        const double zm = (z0 + z1) * 0.5;
        const std::array<std::array<double, 3>, faceCount> centers{{
            {{x0, ym, zm}}, {{x1, ym, zm}}, {{xm, y0, zm}},
            {{xm, y1, zm}}, {{xm, ym, z0}}, {{xm, ym, z1}}
        }};
        for (uint8_t dir = 0; dir < faceCount; ++dir) {
            if (!faceVisible(centers[dir][0], centers[dir][1], centers[dir][2], dir, cameraEye)) continue;
            for (uint8_t edge : boxFaceEdges[dir]) {
                edgeMask |= static_cast<uint16_t>(1u << edge);
            }
        }
    }

    for (size_t edge = 0; edge < edgeCount; ++edge) {
        if ((edgeMask & (1u << edge)) == 0) continue;
        const std::array<double, 3>& first = corners[cubeEdges[edge][0]];
        const std::array<double, 3>& second = corners[cubeEdges[edge][1]];
        output.push_back({{first[0], first[1], first[2], second[0], second[1], second[2], 0, 0, 0},
                          color, width, false});
    }
}

std::vector<VoxelCluster> buildVoxelClusters(const std::vector<VoxelPos>& voxels) {
    std::unordered_set<VoxelPos, VoxelHash> remaining;
    remaining.reserve(voxels.size());
    for (const VoxelPos& voxel : voxels) remaining.insert(voxel);

    std::vector<VoxelCluster> clusters;
    std::queue<VoxelPos> pending;
    std::vector<VoxelPos> members;

    while (!remaining.empty()) {
        members.clear();
        const VoxelPos seed = *remaining.begin();
        remaining.erase(remaining.begin());
        pending.push(seed);
        std::unordered_set<VoxelPos, VoxelHash> clusterSet;
        clusterSet.insert(seed);

        while (!pending.empty()) {
            const VoxelPos current = pending.front();
            pending.pop();
            members.push_back(current);
            for (const std::array<int8_t, 3>& normal : faceNormals) {
                const VoxelPos neighbor{current.x + normal[0], current.y + normal[1], current.z + normal[2]};
                const auto found = remaining.find(neighbor);
                if (found == remaining.end()) continue;
                remaining.erase(found);
                clusterSet.insert(neighbor);
                pending.push(neighbor);
            }
        }

        VoxelCluster cluster;
        cluster.faces.reserve(members.size() * 3);
        for (const VoxelPos& member : members) {
            for (uint8_t dir = 0; dir < faceCount; ++dir) {
                const std::array<int8_t, 3>& normal = faceNormals[dir];
                const VoxelPos neighbor{member.x + normal[0], member.y + normal[1], member.z + normal[2]};
                if (clusterSet.find(neighbor) == clusterSet.end()) {
                    cluster.faces.push_back({member.x, member.y, member.z, dir});
                }
            }
        }
        cluster.wire3d = extractMergedEdges(cluster.faces, WireMode::Wire3D, {});
        clusters.push_back(std::move(cluster));
    }
    return clusters;
}

void appendCluster(const VoxelCluster& cluster, WireMode mode, const std::array<float, 3>& cameraEye,
                   uint32_t color, float width, std::vector<Primitive>& output) {
    if (mode == WireMode::Wire3D) {
        output.reserve(output.size() + cluster.wire3d.size());
        for (const MergedSegment& seg : cluster.wire3d) {
            output.push_back({{seg.points[0], seg.points[1], seg.points[2],
                               seg.points[3], seg.points[4], seg.points[5], 0, 0, 0},
                              color, width, false});
        }
        return;
    }
    const std::vector<MergedSegment> segments = extractMergedEdges(cluster.faces, WireMode::Wire25D, cameraEye);
    output.reserve(output.size() + segments.size());
    for (const MergedSegment& seg : segments) {
        output.push_back({{seg.points[0], seg.points[1], seg.points[2],
                           seg.points[3], seg.points[4], seg.points[5], 0, 0, 0},
                          color, width, false});
    }
}

}
