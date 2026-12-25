#pragma once

#include "AtlasRaster.h"
#include <cstdint>
#include <vector>

namespace infinite::atlas::raster {

enum class Palette : uint8_t { Surface, Cave, Nether, NetherRoof, End };

Palette layerPalette(int32_t layerId, int32_t dimension);
bool hasTerrain(Terrain t);
bool hasFloor(Terrain t);
bool isLiquid(Terrain t);
uint32_t rgb(int r, int g, int b);
uint32_t shade(uint32_t c, int delta);
uint32_t mix(uint32_t a, uint32_t b, double t);
uint32_t hash2d(int32_t x, int32_t z, uint32_t seed = 0);
uint32_t paperColor(Palette pal, bool dark, bool night);
uint32_t inkColor(Palette pal, bool dark);
uint32_t shadowColor(Palette pal, bool dark);
uint32_t elevationColor(Palette pal, double y);
uint32_t pigment(Terrain t);
unsigned materialGroup(Terrain t);
void paintPaperBackground(const RasterRequest& view, uint32_t paper, uint32_t ink, std::vector<uint32_t>& argb);

} // namespace infinite::atlas::raster
