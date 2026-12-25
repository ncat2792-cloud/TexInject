#include "AtlasRasterPalette.h"
#include <algorithm>
#include <array>

namespace infinite::atlas::raster {

Palette layerPalette(int32_t layerId, int32_t dimension) {
    if (dimension == 2 || layerId == endIslands) return Palette::End;
    if (dimension == 1) return layerId == netherRoof ? Palette::NetherRoof : Palette::Nether;
    return layerId == surface ? Palette::Surface : Palette::Cave;
}

bool hasTerrain(Terrain t) {
    return t > Terrain::Unknown && t <= Terrain::Ice;
}

bool hasFloor(Terrain t) {
    return hasTerrain(t) && t != Terrain::Void && t != Terrain::CaveWall;
}

bool isLiquid(Terrain t) {
    return t == Terrain::Water || t == Terrain::Lava;
}

uint32_t rgb(int r, int g, int b) {
    return 0xff000000U | (static_cast<uint32_t>(std::clamp(r, 0, 255)) << 16) |
        (static_cast<uint32_t>(std::clamp(g, 0, 255)) << 8) |
        static_cast<uint32_t>(std::clamp(b, 0, 255));
}

uint32_t shade(uint32_t c, int delta) {
    return rgb(static_cast<int>((c >> 16) & 255) + delta,
        static_cast<int>((c >> 8) & 255) + delta, static_cast<int>(c & 255) + delta);
}

uint32_t mix(uint32_t a, uint32_t b, double t) {
    const uint32_t alpha = static_cast<uint32_t>(std::clamp(t, 0.0, 1.0) * 256.0 + 0.5);
    const uint32_t inv = 256 - alpha;
    const uint32_t rb = (((a & 0x00ff00ffU) * inv + (b & 0x00ff00ffU) * alpha) >> 8) & 0x00ff00ffU;
    const uint32_t g = (((a & 0x0000ff00U) * inv + (b & 0x0000ff00U) * alpha) >> 8) & 0x0000ff00U;
    return 0xff000000U | rb | g;
}

uint32_t hash2d(int32_t x, int32_t z, uint32_t seed) {
    uint32_t v = static_cast<uint32_t>(x) * 0x9e3779b9U ^ static_cast<uint32_t>(z) * 0x85ebca6bU ^ seed;
    v ^= v >> 16;
    v *= 0x7feb352dU;
    v ^= v >> 15;
    v *= 0x846ca68bU;
    return v ^ (v >> 16);
}

uint32_t paperColor(Palette pal, bool dark, bool night) {
    constexpr std::array<uint32_t, 5> light{0xfff1e6cd, 0xffe4d8c3, 0xffe9cfc0, 0xffe0cec2, 0xffe8e2d0};
    constexpr std::array<uint32_t, 5> darkPal{0xff221e1a, 0xff1b1a1c, 0xff281c18, 0xff221c1c, 0xff1e1c25};
    const uint32_t base = (dark ? darkPal : light)[static_cast<size_t>(pal)];
    return night ? mix(base, dark ? 0xff121522U : 0xff7b778cU, dark ? 0.30 : 0.28) : base;
}

uint32_t inkColor(Palette pal, bool dark) {
    constexpr std::array<uint32_t, 5> light{0xff3f2f21, 0xff3b342f, 0xff522d26, 0xff45312d, 0xff40364a};
    constexpr std::array<uint32_t, 5> darkPal{0xffbda378, 0xffa89e92, 0xffcb927a, 0xffb59488, 0xffb2a2c7};
    return (dark ? darkPal : light)[static_cast<size_t>(pal)];
}

uint32_t shadowColor(Palette pal, bool dark) {
    if (!dark) return inkColor(pal, false);
    constexpr std::array<uint32_t, 5> darkShadow{0xff0e0b09, 0xff0c0b0d, 0xff140a08, 0xff100b0b, 0xff0c0b13};
    return darkShadow[static_cast<size_t>(pal)];
}

uint32_t elevationColor(Palette pal, double y) {
    constexpr std::array<std::array<uint32_t, 3>, 5> ramps{{
        {0xff4f8783, 0xffb89f64, 0xfff3e8cf},
        {0xff665d58, 0xffad9371, 0xffdec9ae},
        {0xff944c42, 0xffc08060, 0xffdfb896},
        {0xff6d6065, 0xffa68a81, 0xffdcc0a4},
        {0xff8a7a9b, 0xffb4a77b, 0xffefe4b2},
    }};
    const auto& r = ramps[static_cast<size_t>(pal)];
    return y < 72.0 ? mix(r[0], r[1], (y + 64.0) / 136.0) : mix(r[1], r[2], (y - 72.0) / 184.0);
}

uint32_t pigment(Terrain t) {
    switch (t) {
        case Terrain::Grass: return 0xff7e9d5e;
        case Terrain::Soil: return 0xffbc9368;
        case Terrain::Rock: return 0xff9d9c92;
        case Terrain::Sand: return 0xffe1c584;
        case Terrain::Water: return 0xff5b919f;
        case Terrain::Lava: return 0xffda6438;
        case Terrain::Snow: return 0xffe2e8e0;
        case Terrain::Wood: return 0xffa77e52;
        case Terrain::Masonry: return 0xffb58d74;
        case Terrain::DeepStone: return 0xff7e7a75;
        case Terrain::Netherrack: return 0xffae5f51;
        case Terrain::SoulSand: return 0xff9a816b;
        case Terrain::EndStone: return 0xffd5cb8d;
        case Terrain::Void: return 0xffb0a3b4;
        case Terrain::CaveWall: return 0xff948270;
        case Terrain::Wetland: return 0xff6e907b;
        case Terrain::Basalt: return 0xff7c7375;
        case Terrain::Crimson: return 0xffb45b63;
        case Terrain::Warped: return 0xff5b9a8d;
        case Terrain::Ice: return 0xff95c1cc;
        default: return 0;
    }
}

unsigned materialGroup(Terrain t) {
    switch (t) {
        case Terrain::Grass:
        case Terrain::Soil:
        case Terrain::Wetland: return 1;
        case Terrain::Rock:
        case Terrain::DeepStone:
        case Terrain::Basalt: return 2;
        case Terrain::Wood:
        case Terrain::Masonry: return 3;
        default: return 4 + static_cast<unsigned>(t);
    }
}

void paintPaperBackground(const RasterRequest& view, uint32_t paper, uint32_t ink, std::vector<uint32_t>& argb) {
    // Paper texture depends only on dimensions, theme, and palette; cache per thread so 220ms rasters just memcpy.
    struct PaperCache {
        int width = 0, height = 0;
        bool dark = false;
        uint32_t paper = 0, ink = 0;
        std::vector<uint32_t> pixels;
    };
    thread_local PaperCache cache;
    const size_t pixelCount = static_cast<size_t>(view.width) * static_cast<size_t>(view.height);
    if (cache.width == view.width && cache.height == view.height &&
        cache.dark == view.dark && cache.paper == paper && cache.ink == ink &&
        cache.pixels.size() == pixelCount) {
        std::copy(cache.pixels.begin(), cache.pixels.end(), argb.begin());
        return;
    }

    const auto lerpVal = [](double a, double b, double t) { return a + (b - a) * t; };
    const double xUnit = 2.0 / view.width, yUnit = 2.0 / view.height;
    const auto noise = [](int x, int y) { return static_cast<double>(hash2d(x, y, 0xc872b0U) % 25U) - 12.0; };
    const bool drawGrid = view.width >= 200 && view.height >= 160;
    constexpr int gridStep = 56;
    const double gridAlpha = view.dark ? 0.068 : 0.052;
    const double tickAlpha = view.dark ? 0.13 : 0.10;
    const double mottleScale = view.dark ? 0.36 : 0.52;
    const double vignette = view.dark ? 10.0 : 14.0;
    std::array<double, maxRasterDimension / 32 + 2> upper{}, lower{};
    for (int y = 0; y < view.height; ++y) {
        const int row = y / 32;
        if (y % 32 == 0) {
            for (int i = 0; i <= view.width / 32 + 1; ++i) {
                upper[i] = noise(i, row);
                lower[i] = noise(i, row + 1);
            }
        }
        const double fy = (y % 32) / 32.0;
        const double ny = (y + 0.5) * yUnit - 1.0;
        const int gy = y % gridStep;
        const bool onH = drawGrid && gy == 0;
        const bool nearH = drawGrid && (gy <= 3 || gy >= gridStep - 3);
        for (int x = 0; x < view.width; ++x) {
            const int col = x / 32;
            const double fx = (x % 32) / 32.0;
            const double mottle = lerpVal(lerpVal(upper[col], upper[col + 1], fx),
                lerpVal(lower[col], lower[col + 1], fx), fy);
            const double nx = (x + 0.5) * xUnit - 1.0;
            const double corners = (nx * nx + ny * ny) * 0.5;
            const uint32_t seed = hash2d(x, y);
            const int fibre = static_cast<int>((seed >> 26) % (view.dark ? 4U : 5U)) - (view.dark ? 1 : 2);
            const int fleck = seed % 577U == 0 ? (view.dark ? 6 : 10) : 0;
            const int tone = static_cast<int>(mottle * mottleScale + (view.dark ? 2 : 3) -
                vignette * corners * corners) + fibre - fleck;
            uint32_t c = shade(paper, tone);
            if (drawGrid) {
                const int gx = x % gridStep;
                const bool onV = gx == 0;
                const bool nearV = gx <= 3 || gx >= gridStep - 3;
                if ((onH && nearV) || (onV && nearH)) c = mix(c, ink, tickAlpha);
                else if (onH || onV) c = mix(c, ink, gridAlpha);
            }
            argb[static_cast<size_t>(y) * view.width + x] = c;
        }
    }
    cache = {view.width, view.height, view.dark, paper, ink, argb};
}

} // namespace infinite::atlas::raster
