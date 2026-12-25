#pragma once

#include "building/ChunkedBlueprint.h"
#include <cstdint>
#include <filesystem>
#include <string_view>

namespace infinite::formats {

// Streams a ChunkedBlueprint directly to disk in bounded RAM (< 32 MiB) for up to 1B voxels.
// Supported formats: "ibuild", "infinity", "schematic", "schem", "litematic", "bdx".
// Returns total output bytes written.
uint64_t streamWriteBlueprintFile(
    const building::ChunkedBlueprint& blueprint,
    std::string_view format,
    const std::filesystem::path& outputPath);

}
