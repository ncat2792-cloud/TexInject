#include "AtlasRaster.h"
#include "AtlasRasterPalette.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <numbers>

namespace infinite::atlas {
namespace {

using namespace raster;
constexpr double isoDiagonal = 0.7071067811865475;
constexpr double isoPitch = 0.56;
constexpr double isoRise = 0.18;
constexpr double minScale = 0.5;
constexpr double maxScale = 96.0;
constexpr size_t maxPolyPoints = 16;
constexpr std::array<int, 4> neighborDx{0, 1, 0, -1};
constexpr std::array<int, 4> neighborDz{-1, 0, 1, 0};

struct Pt { double x = 0, y = 0; };
using Quad = std::array<Pt, 4>;


double lerp(double a, double b, double t) { return a + (b - a) * t; }
Pt between(Pt a, Pt b, double t) { return {lerp(a.x, b.x, t), lerp(a.y, b.y, t)}; }

struct Cell {
    int32_t x = 0, z = 0, y = 0;
    int32_t objectY = noObject;
    uint32_t flags = 0;
    Terrain material = Terrain::Unknown;
    float freshness = 1.0f;
    float detailBlend = 0.0f;
    Quarters detail{};
};

using Neighbors = std::array<const Cell*, 4>;

class Painter {
public:
    Painter(const RasterRequest& req, std::vector<uint32_t>& buf, RasterMetrics& out)
        : view(req), pal(layerPalette(req.layerId, req.dimension)),
          paper(paperColor(pal, req.dark, req.night)), ink(inkColor(pal, req.dark)),
          shadow(shadowColor(pal, req.dark)), argb(buf), metrics(out) {
        if (view.mode == RasterMode::Plan) {
            const double rad = std::remainder(view.headingDegrees, 360.0) * (std::numbers::pi / 180.0);
            cosH = std::cos(rad);
            sinH = std::sin(rad);
        }
    }

    void paint(const std::vector<Cell>& cells, const Layer& layer, int minBx, int maxBx, int minBz, int maxBz) {
        if (cells.empty()) {
            paintPaper();
            paintSteps(layer, minBx, maxBx, minBz, maxBz);
            return;
        }
        int32_t minX = cells[0].x, maxX = minX;
        int32_t minZ = cells[0].z, maxZ = minZ;
        for (const Cell& c : cells) {
            if (c.x < minX) minX = c.x;
            if (c.x > maxX) maxX = c.x;
            if (c.z < minZ) minZ = c.z;
            if (c.z > maxZ) maxZ = c.z;
        }
        const int32_t spanX = maxX - minX + 1;
        const int32_t spanZ = maxZ - minZ + 1;
        // Flat bounded grid replaces per-cell hash nodes with O(1) array indexing on every 220ms raster.
        std::vector<const Cell*> grid(static_cast<size_t>(spanX) * static_cast<size_t>(spanZ), nullptr);
        std::vector<const Cell*> ordered;
        ordered.reserve(cells.size());
        for (const Cell& c : cells) {
            grid[static_cast<size_t>(c.x - minX) * static_cast<size_t>(spanZ) + static_cast<size_t>(c.z - minZ)] = &c;
            ordered.push_back(&c);
        }
        std::sort(ordered.begin(), ordered.end(), [](const Cell* a, const Cell* b) {
            const int32_t da = a->x + a->z, db = b->x + b->z;
            return da == db ? a->x < b->x : da < db;
        });
        const auto cellAt = [&](int32_t x, int32_t z) -> const Cell* {
            if (x < minX || x > maxX || z < minZ || z > maxZ) return nullptr;
            return grid[static_cast<size_t>(x - minX) * static_cast<size_t>(spanZ) + static_cast<size_t>(z - minZ)];
        };
        const auto adjacent = [&](const Cell& c) {
            return Neighbors{cellAt(c.x, c.z - 1), cellAt(c.x + 1, c.z),
                cellAt(c.x, c.z + 1), cellAt(c.x - 1, c.z)};
        };

        paintPaper();
        std::vector<const Cell*> visible;
        const bool plan = view.mode == RasterMode::Plan;
        for (const Cell* cell : ordered) {
            const Neighbors nb = adjacent(*cell);
            if (!paintGround(*cell, nb)) continue;
            if (plan) visible.push_back(cell);
            else paintObjects(*cell, nb);
        }
        paintSteps(layer, minBx, maxBx, minBz, maxBz);
        if (plan && view.contours && view.pixelsPerCell >= 2.0) {
            metrics.contourInterval = view.pixelsPerCell >= 8.0 ? 8 : 16;
            for (const Cell* c : visible) {
                const Cell* east = cellAt(c->x + 1, c->z);
                const Cell* south = cellAt(c->x, c->z + 1);
                if (!east || !south) continue;
                const Cell* diag = cellAt(c->x + 1, c->z + 1);
                if (diag) paintContours(*c, *east, *diag, *south);
            }
        }
        if (plan && view.details) {
            for (const Cell* c : visible) paintObjects(*c, adjacent(*c));
        }
    }

private:
    Pt project(double x, double z, double y) const {
        const double dx = x - view.centerX;
        const double dz = z - view.centerZ;
        if (view.mode == RasterMode::Plan) {
            return {view.width * 0.5 + view.pixelsPerCell * (dx * cosH + dz * sinH),
                view.height * 0.5 + view.pixelsPerCell * (-dx * sinH + dz * cosH)};
        }
        const double rise = view.mode == RasterMode::Relief ? (y - view.referenceY) * isoRise : 0.0;
        return {view.width * 0.5 + view.pixelsPerCell * (dx - dz) * isoDiagonal,
            view.height * 0.5 + view.pixelsPerCell * ((dx + dz) * isoDiagonal * isoPitch - rise)};
    }

    Quad square(double x0, double z0, double x1, double z1, double y) const {
        return {project(x0, z0, y), project(x1, z0, y), project(x1, z1, y), project(x0, z1, y)};
    }

    bool onPage(std::initializer_list<Pt> pts, double margin = 0.0) const {
        double l = 1e18, t = 1e18, r = -1e18, b = -1e18;
        for (const Pt& p : pts) {
            l = std::min(l, p.x); r = std::max(r, p.x);
            t = std::min(t, p.y); b = std::max(b, p.y);
        }
        return l < view.width + margin && r >= -margin && t < view.height + margin && b >= -margin;
    }

    void includeHeight(int32_t y) {
        if (!metrics.hasElevation) {
            metrics.hasElevation = true;
            metrics.minY = metrics.maxY = y;
        } else {
            metrics.minY = std::min(metrics.minY, y);
            metrics.maxY = std::max(metrics.maxY, y);
        }
    }

    void pixel(int x, int y, uint32_t color, double opacity) {
        const size_t idx = static_cast<size_t>(y) * view.width + x;
        argb[idx] = opacity < 1.0 ? mix(argb[idx], color, opacity) : color;
    }

    void fill(const Pt* pts, size_t count, uint32_t color, double opacity = 1.0, bool grain = false) {
        if (count < 3 || count > maxPolyPoints) return;
        double minY = pts[0].y, maxY = minY;
        for (size_t i = 1; i < count; ++i) {
            minY = std::min(minY, pts[i].y);
            maxY = std::max(maxY, pts[i].y);
        }
        const int y0 = static_cast<int>(std::ceil(std::clamp(minY - 0.5, 0.0, double(view.height))));
        const int y1 = static_cast<int>(std::ceil(std::clamp(maxY - 0.5, 0.0, double(view.height))));
        for (int y = y0; y < y1; ++y) {
            const double sy = y + 0.5;
            std::array<double, maxPolyPoints> xs{};
            size_t used = 0;
            for (size_t i = 0, last = count - 1; i < count; last = i++) {
                const Pt& a = pts[last];
                const Pt& b = pts[i];
                if ((a.y <= sy) == (b.y <= sy)) continue;
                xs[used++] = lerp(a.x, b.x, (sy - a.y) / (b.y - a.y));
            }
            std::sort(xs.begin(), xs.begin() + used);
            for (size_t i = 1; i < used; i += 2) {
                const int left = static_cast<int>(std::ceil(std::clamp(xs[i - 1] - 0.5, 0.0, double(view.width))));
                const int right = static_cast<int>(std::ceil(std::clamp(xs[i] - 0.5, 0.0, double(view.width))));
                for (int x = left; x < right; ++x) {
                    const int tooth = grain ? static_cast<int>(hash2d(x, y, 0x45aeU) % 9U) - 4 : 0;
                    pixel(x, y, grain ? shade(color, tooth) : color, opacity);
                }
            }
        }
    }

    void shape(std::initializer_list<Pt> pts, uint32_t color, double opacity = 1.0) {
        fill(pts.begin(), pts.size(), color, opacity);
    }

    void line(Pt a, Pt b, double width, uint32_t color, double opacity = 1.0) {
        const double r = width * 0.5 + 0.5;
        const double dx = b.x - a.x, dy = b.y - a.y;
        const double len2 = dx * dx + dy * dy;
        const int x0 = static_cast<int>(std::clamp(std::min(a.x, b.x) - r, 0.0, double(view.width)));
        const int y0 = static_cast<int>(std::clamp(std::min(a.y, b.y) - r, 0.0, double(view.height)));
        const int x1 = static_cast<int>(std::ceil(std::clamp(std::max(a.x, b.x) + r, 0.0, double(view.width))));
        const int y1 = static_cast<int>(std::ceil(std::clamp(std::max(a.y, b.y) + r, 0.0, double(view.height))));
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) {
                const double ax = x + 0.5 - a.x, ay = y + 0.5 - a.y;
                const double t = len2 > 0.0 ? std::clamp((ax * dx + ay * dy) / len2, 0.0, 1.0) : 0.0;
                const double rx = ax - t * dx, ry = ay - t * dy;
                const double d2 = rx * rx + ry * ry;
                if (d2 < r * r) pixel(x, y, color, std::min(r - std::sqrt(d2), 1.0) * opacity);
            }
        }
    }

    void paintPaper() { paintPaperBackground(view, paper, ink, argb); }

    uint32_t agedColor(uint32_t color, const Cell& cell) const {
        if (view.night) color = mix(color, view.dark ? 0xff3b3e57U : 0xff78738cU, view.dark ? 0.22 : 0.25);
        if (view.dark) color = mix(color, paper, 0.14);
        const uint32_t faded = mix(paper, ink, hasFloor(cell.material) ? 0.085 : 0.20);
        return mix(faded, color, cell.freshness);
    }

    uint32_t terrainColor(const Cell& cell, const Neighbors& nb) const {
        uint32_t c = pigment(cell.material);
        if (hasFloor(cell.material) && !isLiquid(cell.material)) {
            const double relief = view.mode == RasterMode::Flat ? 0.39 : 0.24;
            c = mix(c, elevationColor(pal, cell.y), relief);
            const auto h = [&](int idx) {
                const Cell* a = nb[idx];
                return static_cast<double>(a && hasFloor(a->material) ? a->y : cell.y);
            };
            const double slope = (h(1) + h(2) - h(3) - h(0)) * 0.77;
            c = shade(c, static_cast<int>(std::clamp(slope, -22.0, 19.0)));
        }
        c = shade(c, static_cast<int>(hash2d(cell.x, cell.z) % 11U) - 5);
        return agedColor(c, cell);
    }

    void paintFace(const Cell& cell, const Cell* nb, const Quad& top, int edge, uint32_t color) {
        if (!nb || !hasFloor(nb->material) || cell.y <= nb->y) return;
        const Pt a = top[edge], b = top[edge + 1];
        const double drop = (static_cast<double>(cell.y) - nb->y) * view.pixelsPerCell * isoRise;
        const Pt loA{a.x, a.y + drop}, loB{b.x, b.y + drop};
        if (!onPage({a, b, loA, loB})) return;
        const uint32_t face = mix(color, shadow, (edge == 1 ? 0.30 : 0.20) * (0.55 + cell.freshness * 0.45));
        const Quad q{a, b, loB, loA};
        fill(q.data(), 4, face, 1.0, true);
        if (view.pixelsPerCell < 6.0 || drop < 3.0) return;
        const uint32_t seed = hash2d(cell.x, cell.z, static_cast<uint32_t>(edge));
        for (int i = 1; i <= 3; ++i) {
            const double frac = (i + ((seed >> (i * 3)) & 7U) / 12.0) * 0.18;
            const Pt s = between(between(a, b, i * 0.08), between(loA, loB, i * 0.08), frac);
            const Pt e = between(between(a, b, 0.56 + i * 0.09), between(loA, loB, 0.56 + i * 0.09), frac);
            line(s, e, 0.65, shadow, view.dark ? 0.36 : 0.30);
        }
    }

    bool paintGround(const Cell& cell, const Neighbors& nb) {
        const double scale = view.pixelsPerCell;
        const bool floor = hasFloor(cell.material);
        const double renderY = floor ? cell.y : view.referenceY;
        const Quad top = square(cell.x, cell.z, cell.x + 1, cell.z + 1, renderY);
        const Pt center = project(cell.x + 0.5, cell.z + 0.5, renderY);
        const bool groundOn = onPage({top[0], top[1], top[2], top[3]}, 1.0);
        const bool faces = view.mode == RasterMode::Relief && floor;
        bool faceOn = false;
        if (faces && !groundOn) {
            for (int edge : {1, 2}) {
                const Cell* a = nb[edge];
                if (!a || !hasFloor(a->material) || a->y >= cell.y) continue;
                const double drop = (static_cast<double>(cell.y) - a->y) * scale * isoRise;
                faceOn |= onPage({top[edge], top[edge + 1], {top[edge].x, top[edge].y + drop},
                    {top[edge + 1].x, top[edge + 1].y + drop}});
            }
        }
        const bool objectOn = view.details && cell.flags && onPage({center}, scale * 1.1);
        if (!groundOn && !faceOn) return objectOn;

        const uint32_t color = terrainColor(cell, nb);
        if (floor) includeHeight(cell.y);
        if (faces) {
            paintFace(cell, nb[1], top, 1, color);
            paintFace(cell, nb[2], top, 2, color);
        }
        if (!groundOn) return objectOn;

        const uint32_t seed = hash2d(cell.x, cell.z, 0xd3a1U);
        std::array<Pt, 12> outline{};
        std::array<size_t, 5> edgeStarts{};
        size_t count = 0;
        for (size_t edge = 0; edge < 4; ++edge) {
            const Pt a = top[edge], b = top[(edge + 1) % 4];
            edgeStarts[edge] = count;
            outline[count++] = a;
            if (nb[edge] || scale < 3.0) continue;
            const uint32_t es = seed >> (edge * 6);
            outline[count++] = between(between(a, b, 0.20 + (es & 7U) * 0.024), center, 0.09 + (es & 7U) * 0.018);
            outline[count++] = between(between(a, b, 0.68 + ((es >> 3) & 7U) * 0.020), center, 0.035 + ((es >> 3) & 7U) * 0.016);
        }
        edgeStarts[4] = count;
        fill(outline.data(), count, color, 1.0, true);

        if (view.details && (floor || cell.material == Terrain::CaveWall) && scale >= 4.0 && cell.detailBlend > 0.0f)
            paintDetail(cell, color);
        if (scale < 2.5) return true;
        for (size_t edge = 0; edge < 4; ++edge) {
            const Cell* a = nb[edge];
            if (a) {
                if (edge >= 2 || materialGroup(cell.material) == materialGroup(a->material)) continue;
                const bool shore = isLiquid(cell.material) || isLiquid(a->material);
                line(top[edge], top[(edge + 1) % 4], shore ? 0.95 : 0.61, shadow,
                    (shore ? 0.62 : 0.32) * (0.74 + cell.freshness * 0.26));
            } else {
                for (size_t i = edgeStarts[edge]; i < edgeStarts[edge + 1]; ++i)
                    line(outline[i], outline[(i + 1) % count], 0.95, ink,
                        view.dark ? (0.44 + cell.freshness * 0.22) : (0.48 + cell.freshness * 0.20));
            }
        }
        if (scale >= 6.0 && (isLiquid(cell.material) || !floor)) {
            const double jitter = (seed & 31U) / 96.0;
            const double inset = 0.16 + ((seed >> 8) & 3U) * 0.045;
            const Pt s = project(cell.x + inset, cell.z + 0.33 + jitter, renderY);
            const Pt m = project(cell.x + 0.47, cell.z + 0.31 + jitter, renderY);
            const Pt e = project(cell.x + 0.84 - inset * 0.21, cell.z + 0.36 + jitter, renderY);
            const uint32_t ripple = floor ? mix(view.dark ? 0xffd9eaeeU : paper, color, 0.24) : ink;
            line(s, m, 0.64, ripple, (floor ? 0.44 : 0.24) * (0.6 + cell.freshness * 0.4));
            line(m, e, 0.64, ripple, (floor ? 0.44 : 0.24) * (0.6 + cell.freshness * 0.4));
        }
        return true;
    }

    void paintDetail(const Cell& cell, uint32_t base) {
        const double blend = std::clamp(static_cast<double>(cell.detailBlend), 0.0, 1.0);
        for (size_t i = 0; i < cell.detail.size(); ++i) {
            const Detail& d = cell.detail[i];
            if (!hasTerrain(d.material)) continue;
            const int east = static_cast<int>(i & 1U), south = static_cast<int>(i >> 1U);
            const double x = cell.x + east * 0.5, z = cell.z + south * 0.5;
            const Quad q = square(x + (east ? 0 : 0.115), z + (south ? 0 : 0.115),
                x + (east ? 0.385 : 0.5), z + (south ? 0.385 : 0.5), cell.y);
            if (!onPage({q[0], q[1], q[2], q[3]})) continue;
            uint32_t pig = pigment(d.material);
            if (hasFloor(d.material) && !isLiquid(d.material))
                pig = mix(pig, elevationColor(pal, d.y), 0.24);
            fill(q.data(), 4, mix(base, agedColor(pig, cell), blend * 0.80), 1.0, true);
        }
    }

    void paintTree(const Cell& cell, uint32_t seed, Pt foot) {
        const double size = std::clamp(view.pixelsPerCell * (0.60 + (seed & 7U) * 0.035), 2.7, 47.0);
        const auto p = [&](double x, double y) { return Pt{foot.x + x * size, foot.y + y * size}; };
        const bool winter = (cell.flags & SnowTree) != 0;
        const bool tapered = winter || (seed & 16U) || pal == Palette::Nether;
        const uint32_t lighter = winter ? 0xffdbe2d2U
            : (cell.flags & Cherry) ? 0xffdfa2b3U
            : cell.material == Terrain::Crimson ? 0xffbd7980U
            : cell.material == Terrain::Warped ? 0xff8eb3a1U : 0xffa1a96cU;
        const uint32_t leaf = agedColor(lighter, cell);
        const uint32_t dark = mix(leaf, shadow, 0.30 + cell.freshness * 0.14);
        const uint32_t mid = mix(leaf, dark, 0.39);
        shape({p(-0.35, 0.04), p(-0.19, -0.04), p(0.23, -0.01), p(0.42, 0.09),
            p(0.18, 0.15), p(-0.23, 0.13)}, shadow, view.dark ? 0.30 : 0.20);
        line(p(-0.02, -0.46), p(0.02, 0.06), std::clamp(size * 0.10, 0.9, 4.0), shadow, 0.82);
        if (tapered) {
            shape({p(-0.01, -1.06), p(0.18, -0.70), p(0.11, -0.68), p(0.30, -0.46), p(0.21, -0.46),
                p(0.39, -0.22), p(0.18, -0.16), p(-0.07, -0.21), p(-0.22, -0.14), p(-0.38, -0.22),
                p(-0.23, -0.46), p(-0.30, -0.45), p(-0.13, -0.68), p(-0.17, -0.70)}, dark);
            shape({p(-0.01, -1.02), p(0.03, -0.71), p(0.13, -0.65), p(-0.14, -0.58), p(0.06, -0.57),
                p(0.16, -0.46), p(-0.21, -0.37), p(-0.04, -0.31), p(-0.33, -0.24), p(-0.19, -0.48),
                p(-0.26, -0.47), p(-0.11, -0.69)}, leaf);
        } else {
            shape({p(-0.46, -0.58), p(-0.37, -0.77), p(-0.22, -0.81), p(-0.17, -0.94), p(0.02, -0.97),
                p(0.23, -0.87), p(0.31, -0.74), p(0.43, -0.69), p(0.44, -0.48), p(0.26, -0.30),
                p(0.05, -0.29), p(-0.10, -0.34), p(-0.30, -0.31), p(-0.46, -0.45)}, dark);
            shape({p(-0.41, -0.59), p(-0.31, -0.73), p(-0.19, -0.74), p(-0.13, -0.90), p(0.02, -0.91),
                p(0.14, -0.80), p(0.12, -0.64), p(0.23, -0.57), p(0.15, -0.45), p(-0.06, -0.45),
                p(-0.16, -0.39), p(-0.34, -0.42)}, mid);
            shape({p(-0.30, -0.64), p(-0.22, -0.68), p(-0.16, -0.82), p(-0.04, -0.88),
                p(0.01, -0.77), p(-0.07, -0.66), p(-0.03, -0.58), p(-0.18, -0.55)}, leaf);
        }
    }

    void paintRoof(const Cell& cell, int32_t y) {
        const Quad eaves = square(cell.x + 0.13, cell.z + 0.18, cell.x + 0.87, cell.z + 0.83, y);
        const double rise = view.mode == RasterMode::Plan ? 0.0 : view.pixelsPerCell * 0.30;
        Pt peakA = between(eaves[0], eaves[3], 0.47), peakB = between(eaves[1], eaves[2], 0.47);
        peakA.y -= rise; peakB.y -= rise;
        const uint32_t light = agedColor(cell.material == Terrain::Wood ? 0xffbc9370U : 0xffc48167U, cell);
        const uint32_t dark = mix(light, shadow, 0.34);
        const uint32_t wallTint = view.dark ? 0xffcbb699U : paper;
        if (rise > 0.0) {
            const Pt wA{eaves[1].x, eaves[1].y + rise * 0.36};
            const Pt wB{eaves[2].x, eaves[2].y + rise * 0.36};
            const Pt wC{eaves[3].x, eaves[3].y + rise * 0.36};
            shape({peakB, eaves[1], wA, wB, eaves[2]}, mix(dark, wallTint, 0.26));
            shape({eaves[2], eaves[3], wC, wB}, mix(light, wallTint, 0.24));
        }
        shape({eaves[0], eaves[1], peakB, peakA}, light);
        shape({peakA, peakB, eaves[2], eaves[3]}, dark);
        line(peakA, peakB, 0.92, shadow, 0.77);
        line(eaves[2], eaves[3], 0.77, shadow, 0.65);
    }

    void paintBridge(const Cell& cell, int32_t y, bool alongX) {
        const auto deck = [&](double u, double v) {
            return project(cell.x + (alongX ? u : v), cell.z + (alongX ? v : u), y);
        };
        const Quad q{deck(0, 0.30), deck(1, 0.30), deck(1, 0.70), deck(0, 0.70)};
        fill(q.data(), 4, agedColor(0xffbc9470U, cell), 1.0, true);
        line(deck(0, 0.30), deck(1, 0.30), 0.89, shadow, 0.72);
        line(deck(0, 0.70), deck(1, 0.70), 0.89, shadow, 0.72);
    }

    void paintObjects(const Cell& cell, const Neighbors& nb) {
        const double scale = view.pixelsPerCell;
        if (!view.details || scale < 3.5 || !hasFloor(cell.material) || !cell.flags) return;
        const auto ground = [&](double x, double z) { return project(cell.x + x, cell.z + z, cell.y); };
        const Pt center = ground(0.5, 0.5);
        const bool on = onPage({center}, scale);
        const uint32_t seed = hash2d(cell.x, cell.z, 0xab127U);
        const uint32_t roadCol = agedColor(view.dark ? 0xffc6a779U : mix(paper, 0xffba8f55U, 0.36), cell);
        if (on && (cell.flags & (Road | Passage))) {
            const double w = std::clamp(scale * ((cell.flags & Passage) ? 0.27 : 0.19), 1.1, 17.5);
            bool linked = false;
            for (size_t i = 0; i < nb.size(); ++i) {
                if (!nb[i] || !(nb[i]->flags & (Road | Passage | Bridge))) continue;
                const Pt end = ground(0.5 + neighborDx[i] * 0.5, 0.5 + neighborDz[i] * 0.5);
                line(center, end, w + 0.75, shadow, 0.34);
                line(center, end, w, roadCol, 0.90);
                linked = true;
            }
            if (!linked) line(ground(0.29, 0.55), ground(0.72, 0.46), w, roadCol, 0.85);
        }
        if (on && scale >= 6.0 && (cell.flags & Field)) {
            for (int row = 1; row <= 3; ++row) {
                const double s = 0.15 + ((seed >> (row * 3)) & 7U) * 0.014;
                line(ground(s, row * 0.24), ground(0.87, row * 0.24 - 0.035), 0.81, shadow, 0.48);
                line(ground(s, row * 0.24 + 0.065), ground(0.87, row * 0.24 + 0.03), 0.71, roadCol, 0.79);
            }
        }
        const int32_t objY = cell.objectY == noObject ? cell.y : cell.objectY;
        if ((cell.flags & (Bridge | Roof | Pillar)) && onPage({project(cell.x + 0.5, cell.z + 0.5, objY)}, scale)) {
            if (cell.flags & Bridge) {
                const auto isBr = [&](int i) { return nb[i] && (nb[i]->flags & (Bridge | Road)); };
                paintBridge(cell, objY, isBr(1) || isBr(3) || (!isBr(0) && !isBr(2)));
            } else if (cell.flags & Roof) {
                paintRoof(cell, objY);
            } else {
                const Pt top = project(cell.x + 0.5, cell.z + 0.5, objY);
                const double depth = std::clamp(scale * 0.40, 1.1, 12.0);
                line({top.x, top.y + depth}, top, depth * 0.52, shadow, 0.69);
            }
        } else if (on) {
            const double ox = (seed & 15U) / 60.0 - 0.12, oz = ((seed >> 4) & 15U) / 60.0 - 0.12;
            if (cell.flags & (Tree | SnowTree)) paintTree(cell, seed, ground(0.52 + ox, 0.63 + oz));
            else if ((cell.flags & Shrub) && scale >= 6.0) {
                line(ground(0.57, 0.66), ground(0.54 + ox, 0.43), 0.71, shadow, 0.58);
                line(ground(0.56, 0.58), ground(0.66, 0.48 + oz), 0.61, shadow, 0.52 + cell.freshness * 0.13);
            }
        }
    }

    void paintSteps(const Layer& layer, int minBx, int maxBx, int minBz, int maxBz) {
        const uint32_t stepCol = mix(ink, paper, 0.72);
        for (int bx = minBx; bx <= maxBx; ++bx) {
            auto it = layer.steps.lower_bound({bx, minBz});
            while (it != layer.steps.end() && it->first.x == bx && it->first.z <= maxBz) {
                const double cx = it->first.x / 4.0, cz = it->first.z / 4.0;
                const Quad q = square(cx + 0.025, cz + 0.025, cx + 0.225, cz + 0.225, it->second);
                if (onPage({q[0], q[1], q[2], q[3]})) fill(q.data(), 4, stepCol, 0.75, false);
                ++it;
            }
        }
    }

    void paintContours(const Cell& a, const Cell& b, const Cell& c, const Cell& d) {
        for (const Cell* cell : {&a, &b, &c, &d}) {
            if (!hasFloor(cell->material) || isLiquid(cell->material)) return;
        }
        const Quad pts = square(a.x + 0.5, a.z + 0.5, a.x + 1.5, a.z + 1.5, 0);
        if (!onPage({pts[0], pts[1], pts[2], pts[3]}, 1.0)) return;
        const std::array<int32_t, 4> hs{a.y, b.y, c.y, d.y};
        const auto [loIt, hiIt] = std::minmax_element(hs.begin(), hs.end());
        const int64_t lo = *loIt, hi = *hiIt;
        const double center = (static_cast<double>(a.y) + b.y + c.y + d.y) * 0.25;
        const double fresh = (a.freshness + b.freshness + c.freshness + d.freshness) * 0.25;
        const int interval = metrics.contourInterval;
        const int maxStrokes = std::clamp(static_cast<int>(view.pixelsPerCell * 0.43), 1, 10);
        int64_t spacing = interval;
        while ((hi - lo) / spacing > maxStrokes) spacing *= 2;
        const int64_t first = (lo / spacing + (lo % spacing < 0 ? 0 : 1)) * spacing;
        for (int64_t h = first; h <= hi; h += spacing) {
            std::array<Pt, 4> cross{};
            int n = 0;
            for (int i = 0; i < 4; ++i) {
                const int next = (i + 1) % 4;
                if ((hs[i] < h) == (hs[next] < h)) continue;
                const double w = static_cast<double>(h - hs[i]) / (static_cast<double>(hs[next]) - hs[i]);
                cross[n++] = between(pts[i], pts[next], w);
            }
            if (n < 2) continue;
            const bool major = h % (interval * 4) == 0;
            const auto stroke = [&](Pt u, Pt v) {
                if ((u.x - v.x) * (u.x - v.x) + (u.y - v.y) * (u.y - v.y) < 0.5) return;
                line(u, v, major ? 1.05 : 0.67, shadow, (major ? 0.62 : 0.40) * (0.70 + fresh * 0.30));
            };
            if (n == 2) stroke(cross[0], cross[1]);
            else if ((a.y < h) == (center < h)) { stroke(cross[0], cross[1]); stroke(cross[2], cross[3]); }
            else { stroke(cross[0], cross[3]); stroke(cross[1], cross[2]); }
        }
    }

    const RasterRequest& view;
    Palette pal;
    uint32_t paper, ink, shadow;
    double cosH = 1.0, sinH = 0.0;
    std::vector<uint32_t>& argb;
    RasterMetrics& metrics;
};

} // namespace

RasterMetrics renderLayerRaster(const Layer& layer, const Survey& survey,
    const RasterRequest& req, std::string& rgbaOut) {
    if (req.width <= 0 || req.height <= 0 || req.width > maxRasterDimension || req.height > maxRasterDimension)
        throw Error("atlas_raster", "图志光栅尺寸无效");
    if (!std::isfinite(req.pixelsPerCell) || req.pixelsPerCell < minScale || req.pixelsPerCell > maxScale)
        throw Error("atlas_raster", "图志光栅缩放无效");

    // Estimate cell reach needed to cover the full viewport including isometric foreshortening and relief lift.
    const double span = std::hypot(req.width, req.height) / req.pixelsPerCell;
    const int reach = std::min(96, static_cast<int>(std::ceil(span * (req.mode == RasterMode::Plan ? 0.65 : 1.15))) + 4);
    const int cx = static_cast<int>(std::floor(req.centerX));
    const int cz = static_cast<int>(std::floor(req.centerZ));
    const int minZ = cz - reach, maxZ = cz + reach;
    const double fadeTicks = std::max(1, req.fadeMinutes) * 1200.0;
    constexpr double detailRange = 64.0, blendWidth = 16.0;

    thread_local std::vector<Cell> cells;
    cells.clear();
    cells.reserve(static_cast<size_t>((2 * reach + 1) * (2 * reach + 1) / 2));
    for (int x = cx - reach; x <= cx + reach; ++x) {
        auto it = layer.tiles.lower_bound({x, minZ});
        while (it != layer.tiles.end() && it->first.x == x && it->first.z <= maxZ) {
            const Point key = it->first;
            const Tile& tile = it->second;
            ++it;
            if (tile.material == Terrain::Unknown) continue;
            const bool oldEndCap = req.layerId == endIslands && !(tile.flags & Resurveyed) &&
                tile.material == Terrain::Rock && tile.y == survey.maxY;
            if (oldEndCap) continue;
            const double age = static_cast<double>(layer.ticks - tile.seen) / fadeTicks;
            const double faded = std::clamp((age - 0.125) / 0.875, 0.0, 1.0);
            Cell cell{key.x, key.z, tile.y, tile.object, tile.flags & ~Resurveyed, tile.material,
                static_cast<float>(1.0 - faded * 0.72), 0.0f, {}};
            if (req.details) {
                const double dist = std::hypot(key.x * cellWidth + 2.0 - survey.x, key.z * cellWidth + 2.0 - survey.z);
                if (dist < detailRange) {
                    if (const auto d = layer.details.find(key); d != layer.details.end()) {
                        cell.detailBlend = static_cast<float>(std::min(1.0, (detailRange - dist) / blendWidth));
                        cell.detail = d->second;
                    }
                }
            }
            cells.push_back(cell);
        }
    }

    const size_t pixelCount = static_cast<size_t>(req.width) * req.height;
    thread_local std::vector<uint32_t> argb;
    argb.resize(pixelCount);
    RasterMetrics metrics{};
    Painter(req, argb, metrics).paint(cells, layer, (cx - reach) * cellWidth,
        (cx + reach + 1) * cellWidth, minZ * cellWidth, (maxZ + 1) * cellWidth);

    // Android Bitmap.Config.ARGB_8888 copyPixelsFromBuffer expects R, G, B, A bytes in memory order.
    rgbaOut.resize(pixelCount * 4);
    auto* dst = reinterpret_cast<uint8_t*>(rgbaOut.data());
    for (size_t i = 0; i < pixelCount; ++i) {
        const uint32_t px = argb[i];
        dst[i * 4 + 0] = static_cast<uint8_t>((px >> 16) & 0xffU);
        dst[i * 4 + 1] = static_cast<uint8_t>((px >> 8) & 0xffU);
        dst[i * 4 + 2] = static_cast<uint8_t>(px & 0xffU);
        dst[i * 4 + 3] = static_cast<uint8_t>((px >> 24) & 0xffU);
    }
    return metrics;
}

} // namespace infinite::atlas
