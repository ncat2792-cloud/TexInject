#pragma once

#include "Document.h"
#include "BlockMapper.h"
#include "ProjectionShapes.h"
#include "core/Json.h"
#include "core/WorldGeometry.h"
#include <optional>
#include <unordered_map>
#include <vector>

namespace infinite::building {

enum class MatchState : uint8_t {
    Pending = 0,
    WrongBlock = 1,
    WrongState = 2,
    Exact = 3
};

struct ProjectionSettings {
    enum class Mode { All, AtOrAbove, AtOrBelow, Single, Range };
    static constexpr double minimumOpacity = .05, maximumOpacity = 1;
    static constexpr int minimumRange = 1, maximumRange = 64;
    static constexpr int minimumBlocksPerSecond = 1, maximumBlocksPerSecond = 200000;
    static constexpr int minimumPrinterRate = 1, maximumPrinterRate = 20;
    double opacity = .65;
    int rangeChunks = 12;
    int blocksPerSecond = 20;
    int printerRate = 4;
    bool outline = true, worldLayers = false, printerPullFromBackpack = true;
    Mode mode = Mode::All;
    int32_t minY = 0, maxY = 0;
    int rotateX = 0, rotateY = 0;
    void patch(const cJSON& arguments);
    void restore(const cJSON& saved);
    Json json() const;
    static Json schema();
    bool layer(int64_t worldY, int64_t minimumY) const;
    bool chunkIntersectsLayer(int64_t worldChunkMinY, int64_t minimumY) const;
    uint64_t meshStyleKey() const;
};

class Projection {
public:
    using Position = Document::Position;
    struct Material {
        std::string identifier, states;
        uint16_t aux = 0;
        bool native = false;
        std::string bedrockId;
        uint16_t bedrockAux = 0;
        BlockShape shape{};
        CanonicalBlock canonical{};
        std::array<float, 4> fallbackTint{1.0f, 1.0f, 1.0f, 1.0f};
    };
    struct Cell {
        Position position;
        uint32_t material = 0;
        uint32_t chunkIndex = 0;
        uint8_t staticFaceMask = 0x3Fu;
    };
    struct Chunk3D {
        std::array<int32_t, 3> coord{};
        std::vector<uint32_t> cells;
    };

    explicit Projection(const Document& document, const BlockMapper* mapper = nullptr);
    void geometry(Position origin, const ProjectionSettings& settings, const std::array<double, 3>& eye,
        std::vector<render::Primitive>& output) const;
    void buildChunkMesh(size_t chunkIndex, Position origin, const ProjectionSettings& settings,
        const std::vector<MatchState>& matches, const render::ProjectionTexturePack* textures,
        render::ProjectionChunkMesh& out) const;
    Json materialList() const;
    Json targets(Position origin, Position minimum, Position maximum, size_t cursor, size_t limit,
        const BlockMapper& mapper) const;
    std::optional<size_t> findCell(Position pos) const;
    size_t count() const { return cells_.size(); }
    int32_t minRelativeY() const { return minimumY; }
    const std::vector<Cell>& cells() const { return cells_; }
    const std::vector<Material>& materials() const { return materials_; }
    const std::vector<Chunk3D>& chunks3d() const { return chunks_; }

private:
    struct MaterialKey {
        std::string identifier, states;
        uint16_t aux;
        bool native;
        auto operator<=>(const MaterialKey&) const = default;
    };
    void append(const Cell& cell, Position origin, const ProjectionSettings& settings,
        std::vector<render::Primitive>& output) const;
    bool opaqueNeighbor(Position pos, int64_t bottom, Position origin,
        const ProjectionSettings& settings, const std::vector<MatchState>& matches) const;
    std::vector<Material> materials_;
    std::vector<Cell> cells_;
    std::unordered_map<uint64_t, size_t> cellLookup;
    std::vector<Chunk3D> chunks_;
    int32_t minimumY = 0;
};

}
