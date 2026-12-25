#pragma once

#include "core/Json.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace infinite::building {

struct PixelArtMaterial {
    uint8_t index;
    uint32_t argb;
    std::string_view name;
    uint8_t data;
    uint32_t count;
};

struct PixelArtPreview {
    std::vector<uint8_t> indices;
    std::vector<PixelArtMaterial> materials;
};

PixelArtPreview previewPixelArt(std::span<const uint8_t> argb, size_t width);
Json pixelArtLimits();
Json pixelArtCommand(bool exporting, const cJSON& args, std::span<const uint8_t> input, std::string& output);
std::string encodePixelArtBuilding(std::span<const uint8_t> indices, size_t width, size_t height,
    int rotateX = 0, int rotateY = 0);

}
