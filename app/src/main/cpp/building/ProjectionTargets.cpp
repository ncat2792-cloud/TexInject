#include "Projection.h"
#include <cassert>

namespace infinite::building {

Json Projection::targets(Position origin, Position minimum, Position maximum, size_t cursor, size_t limit,
    const BlockMapper& mapper) const {
    assert(limit > 0 && limit <= 64);
    std::array<size_t, 3> dimensions;
    size_t volume = 1;
    for (size_t axis = 0; axis < dimensions.size(); ++axis) {
        const int64_t extent = int64_t{maximum[axis]} - minimum[axis] + 1;
        assert(extent >= 1 && extent <= 32);
        dimensions[axis] = static_cast<size_t>(extent);
        volume *= dimensions[axis];
    }
    if (cursor > volume) throw Error("building_cursor", "投影目标游标越界");
    Json result = object();
    cJSON* rows = cJSON_AddArrayToObject(result.get(), "targets");
    std::map<uint32_t, BlockMapper::Spec> mapped;
    size_t emitted = 0;
    while (cursor < volume) {
        const std::array<size_t, 3> local{cursor % dimensions[0], cursor / dimensions[0] / dimensions[2], cursor / dimensions[0] % dimensions[2]};
        ++cursor;
        std::array<int64_t, 3> world;
        Position source;
        bool representable = true;
        for (size_t axis = 0; axis < world.size(); ++axis) {
            world[axis] = int64_t{minimum[axis]} + static_cast<int64_t>(local[axis]);
            const int64_t relative = world[axis] - origin[axis];
            if (relative < INT32_MIN || relative > INT32_MAX) representable = false;
            else source[axis] = static_cast<int32_t>(relative);
        }
        if (!representable) continue;
        const std::optional<size_t> cellIndex = findCell(source);
        if (!cellIndex) continue;
        const uint32_t materialIndex = cells_[*cellIndex].material;
        std::map<uint32_t, BlockMapper::Spec>::const_iterator found = mapped.find(materialIndex);
        if (found == mapped.end()) {
            const Material& material = materials_[materialIndex];
            const BlockMapper::Spec target = mapper.map({{}, material.identifier, material.states, material.aux, material.native});
            found = mapped.emplace(materialIndex, target).first;
        }
        const BlockMapper::Spec& target = found->second;
        if (target.phase == BlockMapper::Phase::Clear) continue;
        cJSON* row = cJSON_CreateObject();
        cJSON_AddItemToArray(rows, row);
        cJSON_AddNumberToObject(row, "x", world[0]);
        cJSON_AddNumberToObject(row, "y", world[1]);
        cJSON_AddNumberToObject(row, "z", world[2]);
        setString(row, "id", target.identifier);
        cJSON_AddNumberToObject(row, "aux", target.aux);
        cJSON_AddNumberToObject(row, "phase", static_cast<unsigned>(target.phase));
        cJSON_AddBoolToObject(row, "stateful", target.stateful);
        ++emitted;
        if (emitted == limit) break;
    }
    const bool complete = cursor == volume;
    setString(result.get(), "state", complete ? "complete" : "page");
    if (complete) cJSON_AddNullToObject(result.get(), "nextCursor");
    else setString(result.get(), "nextCursor", std::to_string(cursor));
    return result;
}

}
