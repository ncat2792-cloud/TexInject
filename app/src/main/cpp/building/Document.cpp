#include "Document.h"
#include "formats/Infinity.h"
#include "core/Json.h"
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <map>

namespace infinite::building {
namespace {
using Position = Document::Position;
using Consumer = std::function<void(const Document::Block&)>;

bool air(std::string_view id) {
    return id == "air" || id == "minecraft:air" || id == "minecraft:cave_air" || id == "minecraft:void_air";
}

Position coordinate(size_t index, Position dimensions, Position offset = {}) {
    const size_t width = static_cast<size_t>(dimensions[0]), length = static_cast<size_t>(dimensions[2]);
    const std::array<int64_t, 3> local{static_cast<int64_t>(index % width),
        static_cast<int64_t>(index / width / length), static_cast<int64_t>(index / width % length)};
    Position result;
    for (size_t axis = 0; axis < result.size(); ++axis) {
        const int64_t value = local[axis] + offset[axis];
        if (value < INT32_MIN || value > INT32_MAX) throw Error("building_coordinate", "建筑坐标超出范围");
        result[axis] = static_cast<int32_t>(value);
    }
    return result;
}

void visitIBuild(const formats::IBuild& document, const Consumer& consumer) {
    std::map<Position, const formats::IBuild::RawBlock*> raw;
    for (const formats::IBuild::RawBlock& block : document.rawBlocks) raw.emplace(block.position, &block);
    for (size_t index = 0; index < document.indices.size(); ++index) {
        const Position position = coordinate(index, document.dimensions);
        const std::map<Position, const formats::IBuild::RawBlock*>::const_iterator found = raw.find(position);
        if (found != raw.end()) {
            const formats::IBuild::RawBlock& block = *found->second;
            if (!air(block.identifier)) consumer({position, block.identifier, block.stateJson, block.aux, true});
            continue;
        }
        const std::string& state = document.palette[document.indices[index]];
        const size_t bracket = state.find('[');
        const std::string name = state.substr(0, bracket);
        if (!air(name)) consumer({position, name, state.substr(name.size()), 0, false});
    }
}

void visitSchematic(const formats::Schematic& document, const Consumer& consumer) {
    if (const formats::MCEdit* classic = std::get_if<formats::MCEdit>(&document.blocks)) {
        for (size_t index = 0; index < classic->voxels.size(); ++index) {
            const formats::LegacyVoxel& voxel = classic->voxels[index];
            if (voxel.id == 0) continue;
            consumer({coordinate(index, document.dimensions), std::to_string(voxel.id), {}, voxel.data, false});
        }
        return;
    }
    const formats::SpongeV2& blocks = std::get<formats::SpongeV2>(document.blocks);
    for (size_t index = 0; index < blocks.voxels.size(); ++index) {
        const std::string& state = blocks.palette[blocks.voxels[index]];
        const size_t bracket = state.find('[');
        const std::string name = state.substr(0, bracket);
        if (!air(name)) consumer({coordinate(index, document.dimensions), name, state.substr(name.size()), 0, false});
    }
}

void visitLitematic(const formats::Litematic& document, const Consumer& consumer) {
    // Later regions replace earlier placements, including explicit air in overlaps.
    std::map<Position, Document::Block> merged;
    for (const formats::Litematic::Region& region : document.regions) {
        Position minimum = region.position, dimensions;
        for (size_t axis = 0; axis < dimensions.size(); ++axis) {
            dimensions[axis] = static_cast<int32_t>(std::abs(int64_t{region.signedSize[axis]}));
            if (region.signedSize[axis] < 0) minimum[axis] = static_cast<int32_t>(int64_t{minimum[axis]} + region.signedSize[axis] + 1);
        }
        std::vector<std::string> states;
        for (const formats::Litematic::BlockState& state : region.palette) {
            std::string properties;
            for (const std::pair<std::string, std::string>& property : state.properties) {
                if (!properties.empty()) properties += ',';
                properties += property.first + '=' + property.second;
            }
            if (!properties.empty()) properties = '[' + properties + ']';
            states.push_back(std::move(properties));
        }
        for (size_t index = 0; index < region.voxels.size(); ++index) {
            const uint16_t palette = region.voxels[index];
            const Position position = coordinate(index, dimensions, minimum);
            const std::string& name = region.palette[palette].name;
            if (air(name)) merged.erase(position);
            else merged.insert_or_assign(position, Document::Block{position, name, states[palette], 0, false});
        }
    }
    for (const std::pair<const Position, Document::Block>& block : merged) consumer(block.second);
}
}

Document Document::read(std::string_view extension, std::span<const uint8_t> bytes,
    const formats::Bdx::RuntimeLookup& runtime) {
    Document document;
    document.extension = extension;
    if (extension == "bdx") document.data = formats::readBdx(bytes, runtime);
    else if (extension == "ibuild") document.data = formats::readIBuild(bytes);
    else if (extension == "infinity") document.data = formats::readInfinity(bytes);
    else if (extension == "schematic" || extension == "schem") document.data = formats::readSchematic(bytes);
    else if (extension == "litematic") document.data = formats::readLitematic(bytes);
    else throw Error("building_format", "建筑格式尚不支持");
    if (const formats::IBuild* native = std::get_if<formats::IBuild>(&document.data)) document.title = native->name;
    if (const formats::Bdx* bdx = std::get_if<formats::Bdx>(&document.data)) document.title = bdx->author;
    document.visit([&](const Block& block) {
        if (document.blockCount == 0) document.lower = document.upper = block.position;
        for (size_t axis = 0; axis < document.lower.size(); ++axis) {
            document.lower[axis] = std::min(document.lower[axis], block.position[axis]);
            document.upper[axis] = std::max(document.upper[axis], block.position[axis]);
        }
        ++document.blockCount;
    });
    if (document.blockCount == 0) throw Error("building_empty", "建筑中没有非空气方块");
    return document;
}

std::vector<uint8_t> Document::write() const {
    switch (data.index()) {
    case 0: return formats::writeBdx(std::get<formats::Bdx>(data));
    case 1:
        if (extension == "infinity") return formats::writeInfinity(std::get<formats::IBuild>(data));
        return formats::writeIBuild(std::get<formats::IBuild>(data));
    case 2: return formats::writeSchematic(std::get<formats::Schematic>(data));
    case 3: return formats::writeLitematic(std::get<formats::Litematic>(data));
    }
    std::abort();
}

void Document::visit(const Consumer& consumer) const {
    switch (data.index()) {
    case 0:
        for (const formats::Bdx::Block& block : std::get<formats::Bdx>(data).blocks)
            if (!air(block.identifier)) consumer({block.position, block.identifier, block.states, block.aux, true});
        return;
    case 1: visitIBuild(std::get<formats::IBuild>(data), consumer); return;
    case 2: visitSchematic(std::get<formats::Schematic>(data), consumer); return;
    case 3: visitLitematic(std::get<formats::Litematic>(data), consumer); return;
    }
    std::abort();
}

}
