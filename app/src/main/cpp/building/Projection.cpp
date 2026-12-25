#include "Projection.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <map>

namespace infinite::building {
namespace {
constexpr int chunkEdge = 16;
constexpr float mismatchInflation = 0.025f;
constexpr std::array<const char*, 5> modes{"all", "atOrAbove", "atOrBelow", "single", "range"};
// Face order matches ProjectionTextures.kt: 0:-Z(N), 1:+Z(S), 2:-X(W), 3:+X(E), 4:-Y(D), 5:+Y(U)
constexpr std::array<std::array<int, 3>, 6> faceNormals{{{0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}}};
constexpr std::array<float, 6> faceShades{0.86f, 0.86f, 0.76f, 0.76f, 0.62f, 1.0f};
constexpr std::array<std::array<unsigned, 4>, 6> legacyFaces{{{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 4, 6, 2}, {1, 3, 7, 5}, {0, 1, 5, 4}, {2, 6, 7, 3}}};
constexpr std::array<std::array<unsigned, 2>, 12> boxEdges{{{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}}};
// Bitmask of the 2 faces adjacent to each of the 12 box edges (bit f corresponds to faceNormals[f]).
constexpr std::array<uint8_t, 12> edgeFaceMask{
    0x11u, 0x21u, 0x12u, 0x22u, // X-parallel edges
    0x05u, 0x09u, 0x06u, 0x0Au, // Y-parallel edges
    0x14u, 0x18u, 0x24u, 0x28u  // Z-parallel edges
};

int32_t floorDiv16(int32_t value) {
    int32_t q = value / chunkEdge;
    if (value % chunkEdge < 0) --q;
    return q;
}

uint64_t packCoord(int32_t x, int32_t y, int32_t z) {
    constexpr uint64_t mask = (1ULL << 21) - 1ULL;
    const uint64_t ux = static_cast<uint64_t>(static_cast<int64_t>(x) + (1LL << 20)) & mask;
    const uint64_t uy = static_cast<uint64_t>(static_cast<int64_t>(y) + (1LL << 20)) & mask;
    const uint64_t uz = static_cast<uint64_t>(static_cast<int64_t>(z) + (1LL << 20)) & mask;
    return (ux << 42) | (uy << 21) | uz;
}

int32_t whole(const cJSON& object, const char* key, int64_t minimum, int64_t maximum) {
    const int64_t value = integerField(&object, key);
    if (value < minimum || value > maximum) throw Error("invalid_argument", std::string(key) + " 超出范围");
    return static_cast<int32_t>(value);
}

uint32_t argbColor(const std::array<float, 4>& rgb, double opacity) {
    const uint32_t alpha = static_cast<uint32_t>(std::clamp<long>(std::lround(opacity * 255.0), 0, 255));
    const uint32_t red = static_cast<uint32_t>(std::clamp<long>(std::lround(rgb[0] * 255.0), 0, 255));
    const uint32_t green = static_cast<uint32_t>(std::clamp<long>(std::lround(rgb[1] * 255.0), 0, 255));
    const uint32_t blue = static_cast<uint32_t>(std::clamp<long>(std::lround(rgb[2] * 255.0), 0, 255));
    return (alpha << 24) | (red << 16) | (green << 8) | blue;
}

render::Primitive linePrimitive(const std::array<std::array<double, 3>, 8>& vertices,
    unsigned first, unsigned second, uint32_t argb, float width) {
    render::Primitive value{{}, argb, width, false};
    for (size_t axis = 0; axis < 3; ++axis) {
        value.points[axis] = vertices[first][axis];
        value.points[3 + axis] = vertices[second][axis];
        value.points[6 + axis] = vertices[second][axis];
    }
    return value;
}

render::Primitive trianglePrimitive(const std::array<std::array<double, 3>, 8>& vertices,
    unsigned first, unsigned second, unsigned third, uint32_t argb) {
    render::Primitive value{{}, argb, 1.5f, true};
    const std::array<unsigned, 3> indices{first, second, third};
    for (size_t point = 0; point < indices.size(); ++point)
        for (size_t axis = 0; axis < 3; ++axis) value.points[point * 3 + axis] = vertices[indices[point]][axis];
    return value;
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
    case 0: // -Z (North)
        quad.origin = {x1, y0, z0};
        quad.axisU = {-dx, 0.0f, 0.0f};
        quad.axisV = {0.0f, dy, 0.0f};
        quad.uvRect = {1.0f - u1x, 1.0f - v1y, 1.0f - u0x, 1.0f - v0y};
        break;
    case 1: // +Z (South)
        quad.origin = {x0, y0, z1};
        quad.axisU = {dx, 0.0f, 0.0f};
        quad.axisV = {0.0f, dy, 0.0f};
        quad.uvRect = {u0x, 1.0f - v1y, u1x, 1.0f - v0y};
        break;
    case 2: // -X (West)
        quad.origin = {x0, y0, z0};
        quad.axisU = {0.0f, 0.0f, dz};
        quad.axisV = {0.0f, dy, 0.0f};
        quad.uvRect = {u0z, 1.0f - v1y, u1z, 1.0f - v0y};
        break;
    case 3: // +X (East)
        quad.origin = {x1, y0, z1};
        quad.axisU = {0.0f, 0.0f, -dz};
        quad.axisV = {0.0f, dy, 0.0f};
        quad.uvRect = {1.0f - u1z, 1.0f - v1y, 1.0f - u0z, 1.0f - v0y};
        break;
    case 4: // -Y (Down)
        quad.origin = {x0, y0, z0};
        quad.axisU = {dx, 0.0f, 0.0f};
        quad.axisV = {0.0f, 0.0f, dz};
        quad.uvRect = {u0x, 1.0f - u1z, u1x, 1.0f - u0z};
        break;
    default: // +Y (Up)
        quad.origin = {x0, y1, z1};
        quad.axisU = {dx, 0.0f, 0.0f};
        quad.axisV = {0.0f, 0.0f, -dz};
        quad.uvRect = {u0x, u0z, u1x, u1z};
        break;
    }
    return quad;
}

render::ProjectionQuad makePlaneQuad(const std::array<float, 3>& origin, const std::array<float, 3>& axisU,
    const std::array<float, 3>& axisV, uint32_t layer, const std::array<float, 4>& tint, float shade) {
    render::ProjectionQuad quad{};
    quad.origin = origin;
    quad.axisU = axisU;
    quad.axisV = axisV;
    quad.uvRect = {0.0f, 0.0f, 1.0f, 1.0f};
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

} // namespace

void ProjectionSettings::patch(const cJSON& arguments) {
    if (!cJSON_IsObject(&arguments)) throw Error("invalid_argument", "投影参数需要对象");
    ProjectionSettings next = *this;
    for (const cJSON* value = arguments.child; value; value = value->next) {
        const std::string_view key = value->string;
        if (key == "opacity") {
            if (!cJSON_IsNumber(value) || !std::isfinite(value->valuedouble) || value->valuedouble < minimumOpacity || value->valuedouble > maximumOpacity)
                throw Error("invalid_argument", "投影透明度超出 0.05..1");
            next.opacity = value->valuedouble;
        } else if (key == "rangeChunks") next.rangeChunks = whole(arguments, value->string, minimumRange, maximumRange);
        else if (key == "blocksPerSecond")
            next.blocksPerSecond = whole(arguments, value->string, minimumBlocksPerSecond, maximumBlocksPerSecond);
        else if (key == "printerRate")
            next.printerRate = whole(arguments, value->string, minimumPrinterRate, maximumPrinterRate);
        else if (key == "printerPullFromBackpack") {
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "printerPullFromBackpack 需要布尔值");
            next.printerPullFromBackpack = cJSON_IsTrue(value);
        } else if (key == "outline") {
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "outline 需要布尔值");
            next.outline = cJSON_IsTrue(value);
        } else if (key == "layerMode") {
            const std::string modeName = stringField(&arguments, value->string);
            const auto found = std::ranges::find(modes, modeName);
            if (found == modes.end()) throw Error("invalid_argument", "未知投影图层模式");
            next.mode = static_cast<Mode>(found - modes.begin());
        } else if (key == "layerSpace") {
            const std::string space = stringField(&arguments, value->string);
            if (space != "relative" && space != "world") throw Error("invalid_argument", "未知投影图层坐标系");
            next.worldLayers = space == "world";
        } else if (key == "minY") next.minY = whole(arguments, value->string, INT32_MIN, INT32_MAX);
        else if (key == "maxY") next.maxY = whole(arguments, value->string, INT32_MIN, INT32_MAX);
        else if (key == "rotateX") {
            const int32_t angle = whole(arguments, value->string, 0, 270);
            if (angle != 0 && angle != 90 && angle != 180 && angle != 270)
                throw Error("invalid_argument", "rotateX 仅支持 0/90/180/270");
            next.rotateX = angle;
        } else if (key == "rotateY") {
            const int32_t angle = whole(arguments, value->string, 0, 270);
            if (angle != 0 && angle != 90 && angle != 180 && angle != 270)
                throw Error("invalid_argument", "rotateY 仅支持 0/90/180/270");
            next.rotateY = angle;
        } else throw Error("invalid_argument", "未知投影参数 " + std::string(key));
    }
    if (next.mode == Mode::Range && next.minY > next.maxY) throw Error("invalid_argument", "投影图层范围倒置");
    *this = next;
}

Json ProjectionSettings::json() const {
    Json result = object();
    cJSON_AddNumberToObject(result.get(), "opacity", opacity);
    cJSON_AddNumberToObject(result.get(), "rangeChunks", rangeChunks);
    cJSON_AddNumberToObject(result.get(), "blocksPerSecond", blocksPerSecond);
    cJSON_AddNumberToObject(result.get(), "printerRate", printerRate);
    cJSON_AddBoolToObject(result.get(), "printerPullFromBackpack", printerPullFromBackpack);
    cJSON_AddBoolToObject(result.get(), "outline", outline);
    setString(result.get(), "layerMode", modes[static_cast<size_t>(mode)]);
    setString(result.get(), "layerSpace", worldLayers ? "world" : "relative");
    cJSON_AddNumberToObject(result.get(), "minY", minY);
    cJSON_AddNumberToObject(result.get(), "maxY", maxY);
    cJSON_AddNumberToObject(result.get(), "rotateX", rotateX);
    cJSON_AddNumberToObject(result.get(), "rotateY", rotateY);
    return result;
}

void ProjectionSettings::restore(const cJSON& saved) {
    if (!cJSON_IsObject(&saved)) throw Error("invalid_argument", "投影偏好需要对象");
    const cJSON* legacy = cJSON_GetObjectItemCaseSensitive(&saved, "legacy");
    if (!legacy) {
        patch(saved);
        return;
    }
    if (!cJSON_IsObject(legacy)) throw Error("invalid_argument", "旧投影偏好需要对象");
    Json values = object();
    const std::array<std::pair<const char*, const char*>, 5> keys{{
        {"range_chunks", "rangeChunks"}, {"outline_enabled", "outline"},
        {"layer_world_space", "worldLayers"}, {"layer_start", "minY"}, {"layer_end", "maxY"}}};
    for (const auto& key : keys) {
        const cJSON* value = cJSON_GetObjectItemCaseSensitive(legacy, key.first);
        if (!value) continue;
        if (std::string_view(key.second) == "worldLayers") {
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "旧投影图层坐标类型错误");
            setString(values.get(), "layerSpace", cJSON_IsTrue(value) ? "world" : "relative");
        } else cJSON_AddItemToObject(values.get(), key.second, cJSON_Duplicate(value, true));
    }
    if (cJSON_HasObjectItem(legacy, "alpha_percent"))
        cJSON_AddNumberToObject(values.get(), "opacity", integerField(legacy, "alpha_percent") / 100.0);
    if (cJSON_HasObjectItem(legacy, "layer_mode")) {
        const int32_t m = whole(*legacy, "layer_mode", 0, modes.size() - 1);
        setString(values.get(), "layerMode", modes[m]);
    }
    patch(*values);
}

Json ProjectionSettings::schema() {
    Json result = parse(R"([
        {"key":"opacity","label":"投影透明度","type":"number"},
        {"key":"rangeChunks","label":"投影范围","type":"integer","unit":"区块"},
        {"key":"blocksPerSecond","label":"施工速度","type":"integer","unit":"方块/秒","min":1,"max":200000},
        {"key":"printerRate","label":"投影打印速度","type":"integer","unit":"方块/秒","min":1,"max":20},
        {"key":"printerPullFromBackpack","label":"打印机自动背包取材","type":"boolean"},
        {"key":"outline","label":"显示轮廓","type":"boolean"},
        {"key":"layerMode","label":"图层模式","type":"choice","choices":[
            {"value":"all","label":"全部"},{"value":"atOrAbove","label":"指定层及以上"},
            {"value":"atOrBelow","label":"指定层及以下"},{"value":"single","label":"单层"},{"value":"range","label":"范围"}]},
        {"key":"layerSpace","label":"图层坐标","type":"choice","choices":[
            {"value":"relative","label":"建筑相对坐标"},{"value":"world","label":"世界坐标"}]},
        {"key":"minY","label":"最低层 / 单层","type":"integer","widget":"input","min":-2147483648,"max":2147483647},
        {"key":"maxY","label":"最高层","type":"integer","widget":"input","min":-2147483648,"max":2147483647},
        {"key":"rotateX","label":"X 轴旋转","type":"choice","choices":[{"value":0,"label":"0°"},{"value":90,"label":"90°"},{"value":180,"label":"180°"},{"value":270,"label":"270°"}]},
        {"key":"rotateY","label":"Y 轴旋转","type":"choice","choices":[{"value":0,"label":"0°"},{"value":90,"label":"90°"},{"value":180,"label":"180°"},{"value":270,"label":"270°"}]}
    ])");
    cJSON* opacity = cJSON_GetArrayItem(result.get(), 0);
    cJSON_AddNumberToObject(opacity, "min", minimumOpacity);
    cJSON_AddNumberToObject(opacity, "max", maximumOpacity);
    cJSON* range = cJSON_GetArrayItem(result.get(), 1);
    cJSON_AddNumberToObject(range, "min", minimumRange);
    cJSON_AddNumberToObject(range, "max", maximumRange);
    const Json defaults = ProjectionSettings{}.json();
    for (cJSON* field = result->child; field; field = field->next) {
        const std::string key = stringField(field, "key");
        const cJSON* value = cJSON_GetObjectItemCaseSensitive(defaults.get(), key.c_str());
        cJSON_AddItemToObject(field, "default", cJSON_Duplicate(value, true));
    }
    return result;
}

bool ProjectionSettings::layer(int64_t worldY, int64_t minimumY) const {
    int64_t value = worldY;
    if (!worldLayers) value -= minimumY;
    switch (mode) {
    case Mode::All: return true;
    case Mode::AtOrAbove: return value >= minY;
    case Mode::AtOrBelow: return value <= maxY;
    case Mode::Single: return value == minY;
    case Mode::Range: return value >= minY && value <= maxY;
    }
    std::abort();
}

bool ProjectionSettings::chunkIntersectsLayer(int64_t worldChunkMinY, int64_t minimumY) const {
    if (mode == Mode::All) return true;
    int64_t lo = worldChunkMinY;
    int64_t hi = worldChunkMinY + (chunkEdge - 1);
    if (!worldLayers) {
        lo -= minimumY;
        hi -= minimumY;
    }
    switch (mode) {
    case Mode::All: return true;
    case Mode::AtOrAbove: return hi >= minY;
    case Mode::AtOrBelow: return lo <= maxY;
    case Mode::Single: return lo <= minY && minY <= hi;
    case Mode::Range: return hi >= minY && lo <= maxY;
    }
    return true;
}

uint64_t ProjectionSettings::meshStyleKey() const {
    uint64_t h = 14695981039346656037ULL;
    const auto mix = [&](uint64_t v) { h = (h ^ v) * 1099511628211ULL; };
    mix(static_cast<uint64_t>(mode));
    mix(worldLayers ? 1ULL : 0ULL);
    mix(static_cast<uint32_t>(minY));
    mix(static_cast<uint32_t>(maxY));
    mix(static_cast<uint32_t>(rotateX));
    mix(static_cast<uint32_t>(rotateY));
    return h;
}

Projection::Projection(const Document& document, const BlockMapper* mapper) : minimumY(document.minimum()[1]) {
    std::map<MaterialKey, uint32_t> palette;
    std::unordered_map<uint64_t, uint32_t> chunkMap;
    cells_.reserve(document.count());
    cellLookup.reserve(document.count() * 2U + 16U);

    document.visit([&](const Document::Block& block) {
        const MaterialKey key{block.identifier, block.states, block.aux, block.native};
        const auto found = palette.find(key);
        uint32_t index;
        if (found != palette.end()) {
            index = found->second;
        } else {
            Material material;
            material.identifier = block.identifier;
            material.states = block.states;
            material.aux = block.aux;
            material.native = block.native;
            material.bedrockId = block.identifier;
            material.bedrockAux = block.aux;
            if (mapper != nullptr) {
                try {
                    const BlockMapper::Spec spec = mapper->map(block);
                    if (!spec.identifier.empty() && spec.phase != BlockMapper::Phase::Clear) {
                        material.bedrockId = spec.identifier;
                        material.bedrockAux = spec.aux;
                    }
                } catch (const Error&) {}
            }
            material.shape = projectionBlockShape(material.bedrockId, material.bedrockAux, material.states);
            material.canonical = canonicalizeProjectionBlock(material.bedrockId, material.bedrockAux);
            material.fallbackTint = projectionFallbackTint(material.bedrockId, material.bedrockAux);
            index = static_cast<uint32_t>(materials_.size());
            palette.emplace(key, index);
            materials_.push_back(std::move(material));
        }

        const std::array<int32_t, 3> cCoord{
            floorDiv16(block.position[0]), floorDiv16(block.position[1]), floorDiv16(block.position[2])};
        const uint64_t cKey = packCoord(cCoord[0], cCoord[1], cCoord[2]);
        auto [cit, inserted] = chunkMap.emplace(cKey, static_cast<uint32_t>(chunks_.size()));
        if (inserted) chunks_.push_back(Chunk3D{cCoord, {}});
        const uint32_t cIdx = cit->second;

        const size_t cellIndex = cells_.size();
        cells_.push_back(Cell{block.position, index, cIdx, 0x3Fu});
        cellLookup.emplace(packCoord(block.position[0], block.position[1], block.position[2]), cellIndex);
        chunks_[cIdx].cells.push_back(static_cast<uint32_t>(cellIndex));
    });

    // Precompute static 6-face neighbor occlusion once at load time.
    for (Cell& cell : cells_) {
        const Material& mat = materials_[cell.material];
        if (!mat.shape.opaqueCube || mat.shape.count != 1) continue;
        uint8_t mask = 0u;
        for (size_t face = 0; face < 6; ++face) {
            const Position npos{cell.position[0] + faceNormals[face][0],
                cell.position[1] + faceNormals[face][1], cell.position[2] + faceNormals[face][2]};
            const std::optional<size_t> nidx = findCell(npos);
            if (!nidx || !materials_[cells_[*nidx].material].shape.opaqueCube) mask |= static_cast<uint8_t>(1u << face);
        }
        cell.staticFaceMask = mask;
    }
}

std::optional<size_t> Projection::findCell(Position pos) const {
    const auto it = cellLookup.find(packCoord(pos[0], pos[1], pos[2]));
    if (it == cellLookup.end()) return std::nullopt;
    if (cells_[it->second].position != pos) return std::nullopt;
    return it->second;
}

Json Projection::materialList() const {
    Json array(cJSON_CreateArray(), cJSON_Delete);
    for (size_t index = 0; index < materials_.size(); ++index) {
        const Material& m = materials_[index];
        cJSON* item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "index", static_cast<double>(index));
        setString(item, "name", m.bedrockId);
        cJSON_AddNumberToObject(item, "aux", m.bedrockAux);
        setString(item, "states", m.states);
        cJSON_AddItemToArray(array.get(), item);
    }
    return array;
}

bool Projection::opaqueNeighbor(Position pos, int64_t bottom, Position origin,
    const ProjectionSettings& settings, const std::vector<MatchState>& matches) const {
    if (!settings.layer(int64_t{origin[1]} + pos[1], bottom)) return false;
    const std::optional<size_t> found = findCell(pos);
    if (!found) return false;
    const size_t idx = *found;
    if (idx < matches.size() && (matches[idx] == MatchState::WrongBlock || matches[idx] == MatchState::WrongState))
        return false;
    return materials_[cells_[idx].material].shape.opaqueCube;
}

void Projection::buildChunkMesh(size_t chunkIndex, Position origin, const ProjectionSettings& settings,
    const std::vector<MatchState>& matches, const render::ProjectionTexturePack* textures,
    render::ProjectionChunkMesh& out) const {
    out.solidQuads.clear();
    out.cutoutQuads.clear();
    out.mismatchQuads.clear();
    out.outlineVertices.clear();
    assert(chunkIndex < chunks_.size());

    const Chunk3D& chunk = chunks_[chunkIndex];
    const int64_t bottom = int64_t{origin[1]} + minimumY;
    const int32_t baseX = chunk.coord[0] * chunkEdge;
    const int32_t baseY = chunk.coord[1] * chunkEdge;
    const int32_t baseZ = chunk.coord[2] * chunkEdge;
    const bool hasTex = textures != nullptr && textures->layerCount > 1;
    const bool layered = settings.mode != ProjectionSettings::Mode::All;
    const bool hasMatches = !matches.empty();

    constexpr uint32_t kNormalOutlineRgba = 0x90F8F0E8u; // soft pale outline (ABGR)
    constexpr uint32_t kWrongBlockRgba = 0xF52024FFu;
    constexpr uint32_t kWrongStateRgba = 0xF518AEFFu;

    for (uint32_t cellIndex : chunk.cells) {
        const Cell& cell = cells_[cellIndex];
        const int64_t worldY = int64_t{origin[1]} + cell.position[1];
        if (layered && !settings.layer(worldY, bottom)) continue;

        const MatchState state = cellIndex < matches.size() ? matches[cellIndex] : MatchState::Pending;
        if (state == MatchState::Exact) continue;

        const float bx = static_cast<float>(cell.position[0] - baseX);
        const float by = static_cast<float>(cell.position[1] - baseY);
        const float bz = static_cast<float>(cell.position[2] - baseZ);

        if (state == MatchState::WrongBlock || state == MatchState::WrongState) {
            const ShapeBox inflated{{-mismatchInflation, -mismatchInflation, -mismatchInflation},
                {1.0f + mismatchInflation, 1.0f + mismatchInflation, 1.0f + mismatchInflation}};
            const std::array<float, 4> tint = state == MatchState::WrongBlock
                ? std::array<float, 4>{0.96f, 0.14f, 0.12f, 1.0f}
                : std::array<float, 4>{1.0f, 0.68f, 0.08f, 1.0f};
            for (size_t face = 0; face < 6; ++face)
                out.mismatchQuads.push_back(makeFaceQuad(face, bx, by, bz, inflated, 0u, tint, 1u));
            emitChunkOutline(bx, by, bz, inflated, 0x3Fu,
                state == MatchState::WrongBlock ? kWrongBlockRgba : kWrongStateRgba, out.outlineVertices);
            continue;
        }

        const Material& material = materials_[cell.material];
        const size_t faceBase = static_cast<size_t>(cell.material) * 6U;
        const bool faceTable = hasTex && faceBase + 6U <= textures->materialFaceLayers.size();

        if (material.shape.kind == ShapeKind::Cross) {
            const uint32_t layer = faceTable ? textures->materialFaceLayers[faceBase] : 0u;
            const std::array<float, 4> tint = layer > 0u ? std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f} : material.fallbackTint;
            const float h = material.shape.boxes[0].max[1];
            out.cutoutQuads.push_back(makePlaneQuad({bx + 0.15f, by, bz + 0.15f}, {0.70f, 0.0f, 0.70f}, {0.0f, h, 0.0f}, layer, tint, 0.94f));
            out.cutoutQuads.push_back(makePlaneQuad({bx + 0.15f, by, bz + 0.85f}, {0.70f, 0.0f, -0.70f}, {0.0f, h, 0.0f}, layer, tint, 0.88f));
            continue;
        }
        if (material.shape.kind == ShapeKind::Hash) {
            const uint32_t layer = faceTable ? textures->materialFaceLayers[faceBase] : 0u;
            const std::array<float, 4> tint = layer > 0u ? std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f} : material.fallbackTint;
            const float h = material.shape.boxes[0].max[1];
            out.cutoutQuads.push_back(makePlaneQuad({bx + 0.25f, by, bz}, {0.0f, 0.0f, 1.0f}, {0.0f, h, 0.0f}, layer, tint, 0.90f));
            out.cutoutQuads.push_back(makePlaneQuad({bx + 0.75f, by, bz}, {0.0f, 0.0f, 1.0f}, {0.0f, h, 0.0f}, layer, tint, 0.90f));
            out.cutoutQuads.push_back(makePlaneQuad({bx, by, bz + 0.25f}, {1.0f, 0.0f, 0.0f}, {0.0f, h, 0.0f}, layer, tint, 0.94f));
            out.cutoutQuads.push_back(makePlaneQuad({bx, by, bz + 0.75f}, {1.0f, 0.0f, 0.0f}, {0.0f, h, 0.0f}, layer, tint, 0.94f));
            continue;
        }
        if (material.shape.kind == ShapeKind::FlatFloor) {
            const uint32_t layer = faceTable ? textures->materialFaceLayers[faceBase + 5U] : 0u;
            const std::array<float, 4> tint = layer > 0u ? std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f} : material.fallbackTint;
            out.cutoutQuads.push_back(makePlaneQuad({bx, by + 0.04f, bz + 1.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, layer, tint, 1.0f));
            continue;
        }

        const bool cullSolid = material.shape.opaqueCube && material.shape.count == 1;
        uint8_t visibleMask = cullSolid ? cell.staticFaceMask : 0x3Fu;
        if (cullSolid && (layered || hasMatches)) {
            for (size_t face = 0; face < 6; ++face) {
                if ((visibleMask & (1u << face)) != 0u) continue;
                const Position npos{cell.position[0] + faceNormals[face][0],
                    cell.position[1] + faceNormals[face][1], cell.position[2] + faceNormals[face][2]};
                if (!opaqueNeighbor(npos, bottom, origin, settings, matches))
                    visibleMask |= static_cast<uint8_t>(1u << face);
            }
        }
        if (visibleMask == 0u) continue;

        std::vector<render::ProjectionQuad>& dest = material.shape.cutout ? out.cutoutQuads : out.solidQuads;
        for (uint8_t boxIdx = 0; boxIdx < material.shape.count; ++boxIdx) {
            const ShapeBox& box = material.shape.boxes[boxIdx];
            for (size_t face = 0; face < 6; ++face) {
                if ((visibleMask & (1u << face)) == 0u) continue;
                const uint32_t layer = faceTable ? textures->materialFaceLayers[faceBase + face] : 0u;
                const std::array<float, 4> tint = layer > 0u
                    ? std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f}
                    : material.fallbackTint;
                dest.push_back(makeFaceQuad(face, bx, by, bz, box, layer, tint, 0u));
            }
            emitChunkOutline(bx, by, bz, box, visibleMask, kNormalOutlineRgba, out.outlineVertices);
        }
    }
}

void Projection::geometry(Position origin, const ProjectionSettings& settings, const std::array<double, 3>& eye,
    std::vector<render::Primitive>& output) const {
    output.clear();
    const double range = settings.rangeChunks * chunkEdge;
    const double rangeSq = range * range;
    for (const Chunk3D& group : chunks_) {
        const double x = int64_t{origin[0]} + int64_t{group.coord[0]} * chunkEdge;
        const double z = int64_t{origin[2]} + int64_t{group.coord[2]} * chunkEdge;
        const double dx = eye[0] - std::clamp(eye[0], x, x + chunkEdge);
        const double dz = eye[2] - std::clamp(eye[2], z, z + chunkEdge);
        if (dx * dx + dz * dz > rangeSq) continue;
        for (uint32_t index : group.cells) {
            const Cell& cell = cells_[index];
            const double cellX = int64_t{origin[0]} + cell.position[0];
            const double cellZ = int64_t{origin[2]} + cell.position[2];
            const double cdx = eye[0] - std::clamp(eye[0], cellX, cellX + 1);
            const double cdz = eye[2] - std::clamp(eye[2], cellZ, cellZ + 1);
            if (cdx * cdx + cdz * cdz <= rangeSq) append(cell, origin, settings, output);
        }
    }
}

void Projection::append(const Cell& cell, Position origin, const ProjectionSettings& settings,
    std::vector<render::Primitive>& output) const {
    const int64_t bottom = int64_t{origin[1]} + minimumY;
    const int64_t y = int64_t{origin[1]} + cell.position[1];
    if (!settings.layer(y, bottom)) return;
    std::array<bool, 6> visible;
    for (size_t face = 0; face < visible.size(); ++face) {
        const int64_t nx = int64_t{cell.position[0]} + faceNormals[face][0];
        const int64_t ny = int64_t{cell.position[1]} + faceNormals[face][1];
        const int64_t nz = int64_t{cell.position[2]} + faceNormals[face][2];
        const bool representable = nx >= INT32_MIN && nx <= INT32_MAX && ny >= INT32_MIN && ny <= INT32_MAX && nz >= INT32_MIN && nz <= INT32_MAX;
        visible[face] = !representable || !settings.layer(y + faceNormals[face][1], bottom) ||
            !findCell({static_cast<int32_t>(nx), static_cast<int32_t>(ny), static_cast<int32_t>(nz)}).has_value();
    }
    if (std::ranges::none_of(visible, [](bool face) { return face; })) return;
    std::array<std::array<double, 3>, 8> vertices;
    for (size_t vertex = 0; vertex < vertices.size(); ++vertex)
        for (size_t axis = 0; axis < 3; ++axis)
            vertices[vertex][axis] = int64_t{origin[axis]} + cell.position[axis] + static_cast<int64_t>((vertex >> axis) & 1U);
    const Material& material = materials_[cell.material];
    const uint32_t fill = argbColor(material.fallbackTint, settings.opacity);
    for (size_t face = 0; face < visible.size(); ++face) {
        if (!visible[face]) continue;
        const std::array<unsigned, 4>& corners = legacyFaces[face];
        output.push_back(trianglePrimitive(vertices, corners[0], corners[1], corners[2], fill));
        output.push_back(trianglePrimitive(vertices, corners[0], corners[2], corners[3], fill));
    }
    if (!settings.outline) return;
    const uint32_t outline = ((fill >> 24) << 24) | 0x00E0E8F0U;
    for (const std::array<unsigned, 2>& edge : boxEdges)
        output.push_back(linePrimitive(vertices, edge[0], edge[1], outline, 1.5f));
}

}
