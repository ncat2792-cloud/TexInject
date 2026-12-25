#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace infinite::render {

struct Primitive {
    std::array<double, 9> points{};
    uint32_t color;
    float width;
    bool triangle;
};

struct ProjectionQuad {
    std::array<float, 3> origin;
    std::array<float, 3> axisU;
    std::array<float, 3> axisV;
    std::array<float, 4> uvRect;
    std::array<float, 4> tint;
    float shade;
    uint32_t layer;
    uint32_t flags;
};

struct ProjectionOutlineVertex {
    std::array<float, 3> position;
    uint32_t color; // RGBA8 (R in low byte)
};

struct ProjectionChunkMesh {
    std::vector<ProjectionQuad> solidQuads;
    std::vector<ProjectionQuad> cutoutQuads;
    std::vector<ProjectionQuad> mismatchQuads;
    std::vector<ProjectionOutlineVertex> outlineVertices;
};

struct ProjectionTexturePack {
    uint64_t version = 0;
    int32_t tileSize = 16;
    int32_t layerCount = 1;
    std::vector<uint16_t> materialFaceLayers;
    std::vector<uint8_t> rgbaLayers;
};

struct ModelTriangle {
    std::array<float, 3> a, b, c;
    uint32_t entityId;
    std::array<float, 2> uvA{};
    std::array<float, 2> uvB{};
    std::array<float, 2> uvC{};
    uint32_t skinTexture = 0;
};

struct ModelCube {
    std::array<float, 3> origin;
    std::array<float, 3> axisU;
    std::array<float, 3> axisV;
    std::array<float, 3> axisW;
};

struct DissolveVertex {
    std::array<float, 3> position;
    std::array<float, 3> normal;
    std::array<float, 2> uv;
    std::array<float, 4> tint;
    float useAtlas;
    float fracture;
};

}
