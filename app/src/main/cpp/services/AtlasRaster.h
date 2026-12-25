#pragma once

#include "Atlas.h"
#include <cstdint>
#include <string>

namespace infinite::atlas {

constexpr int maxRasterDimension = 960;

enum class RasterMode : uint8_t { Relief, Flat, Plan };

struct RasterRequest {
    int width = 0;
    int height = 0;
    double centerX = 0;      // in 4-block cell units
    double centerZ = 0;      // in 4-block cell units
    double referenceY = 64;  // world block Y
    double pixelsPerCell = 8;
    double headingDegrees = 0;
    int fadeMinutes = 80;
    RasterMode mode = RasterMode::Relief;
    int32_t layerId = surface;
    int32_t dimension = 0;
    bool night = false;
    bool dark = false;
    bool contours = true;
    bool details = true;
};

struct RasterMetrics {
    bool hasElevation = false;
    int32_t minY = 0;
    int32_t maxY = 0;
    int contourInterval = 0;
};

// Renders the visible region of `layer` directly into RGBA_8888 bytes (`width * height * 4`).
RasterMetrics renderLayerRaster(const Layer& layer, const Survey& survey,
    const RasterRequest& view, std::string& rgbaOut);

} // namespace infinite::atlas
