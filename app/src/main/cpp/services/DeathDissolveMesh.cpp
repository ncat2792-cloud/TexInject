#include "DeathDissolve.h"

#include <algorithm>
#include <cmath>

namespace infinite {
namespace {

constexpr std::chrono::milliseconds holdDuration{320};
constexpr std::chrono::milliseconds totalLifetime{1850};
constexpr size_t maximumBursts = 128;
constexpr size_t maxBlocksPerBurst = 240;
constexpr float baseVoxelStep = 0.125f;
constexpr float maxVoxelStep = 0.32f;
constexpr float blockGapScale = 0.48f;
constexpr float uvInwardPull = 0.06f;

uint64_t mix(uint64_t value) {
    value += 0x9e3779b97f4a7c15ULL;
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
    return value ^ (value >> 31);
}

float unitFloat(uint64_t value) {
    return static_cast<float>(static_cast<double>(value >> 11) / static_cast<double>(uint64_t{1} << 53));
}

float length3(const std::array<float, 3>& v) {
    return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

std::array<float, 3> normalized3(std::array<float, 3> v, std::array<float, 3> fallback) {
    const float len = length3(v);
    if (!std::isfinite(len) || len <= 1e-5f) return fallback;
    return {v[0] / len, v[1] / len, v[2] / len};
}

std::array<float, 3> triNormal(const std::array<float, 3>& a, const std::array<float, 3>& b,
    const std::array<float, 3>& c) {
    const float ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
    const float vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
    return normalized3({uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx}, {0.0f, 1.0f, 0.0f});
}

bool projectPoint(const std::array<float, 3>& worldPos, const std::array<float, 3>& eye,
    const std::array<float, 16>& m, float& u, float& v) {
    const float rx = worldPos[0] - eye[0];
    const float ry = worldPos[1] - eye[1];
    const float rz = worldPos[2] - eye[2];
    const float cx = m[0] * rx + m[4] * ry + m[8] * rz + m[12];
    const float cy = m[1] * rx + m[5] * ry + m[9] * rz + m[13];
    const float cw = m[3] * rx + m[7] * ry + m[11] * rz + m[15];
    if (!std::isfinite(cw) || cw <= 0.05f) return false;
    u = (cx / cw) * 0.5f + 0.5f;
    v = (cy / cw) * 0.5f + 0.5f;
    return std::isfinite(u) && std::isfinite(v);
}

std::array<float, 2> mapAtlasUv(size_t slot, const std::array<float, 4>& rect, float u, float v) {
    constexpr float cols = 4.0f;
    constexpr float rows = 2.0f;
    constexpr float insetU = 1.5f / 1024.0f;
    constexpr float insetV = 1.5f / 512.0f;
    const float localU = std::clamp((u - rect[0]) / std::max(rect[2] - rect[0], 1e-4f), 0.0f, 1.0f);
    const float localV = std::clamp((v - rect[1]) / std::max(rect[3] - rect[1], 1e-4f), 0.0f, 1.0f);
    const float tileU0 = static_cast<float>(slot % 4) / cols + insetU;
    const float tileV0 = static_cast<float>(slot / 4) / rows + insetV;
    return {tileU0 + localU * (1.0f / cols - 2.0f * insetU),
            tileV0 + localV * (1.0f / rows - 2.0f * insetV)};
}

std::array<float, 3> rotateEuler(const std::array<float, 3>& v, float rx, float ry, float rz) {
    const float cx = std::cos(rx), sx = std::sin(rx);
    const float cy = std::cos(ry), sy = std::sin(ry);
    const float cz = std::cos(rz), sz = std::sin(rz);
    const float y1 = v[1] * cx - v[2] * sx;
    const float z1 = v[1] * sx + v[2] * cx;
    const float x2 = v[0] * cy + z1 * sy;
    const float z2 = -v[0] * sy + z1 * cy;
    return {x2 * cz - y1 * sz, x2 * sz + y1 * cz, z2};
}

void emitQuadFace(const std::array<float, 3>& v0, const std::array<float, 3>& v1,
    const std::array<float, 3>& v2, const std::array<float, 3>& v3,
    const std::array<float, 3>& normal, const std::array<float, 2>& uv,
    const std::array<float, 4>& tint, float useAtlas, float fracture,
    std::vector<render::DissolveVertex>& output) {
    output.push_back({v0, normal, uv, tint, useAtlas, fracture});
    output.push_back({v1, normal, uv, tint, useAtlas, fracture});
    output.push_back({v2, normal, uv, tint, useAtlas, fracture});
    output.push_back({v0, normal, uv, tint, useAtlas, fracture});
    output.push_back({v2, normal, uv, tint, useAtlas, fracture});
    output.push_back({v3, normal, uv, tint, useAtlas, fracture});
}

void emitCube(const std::array<float, 3>& center, const std::array<float, 3>& half,
    const std::array<float, 3>& uAxis, const std::array<float, 3>& vAxis,
    const std::array<float, 3>& wAxis, const std::array<float, 2>& uv,
    const std::array<float, 4>& tint, float useAtlas, float fracture,
    std::vector<render::DissolveVertex>& output) {
    const std::array<float, 3> pU{uAxis[0] * half[0], uAxis[1] * half[0], uAxis[2] * half[0]};
    const std::array<float, 3> pV{vAxis[0] * half[1], vAxis[1] * half[1], vAxis[2] * half[1]};
    const std::array<float, 3> pW{wAxis[0] * half[2], wAxis[1] * half[2], wAxis[2] * half[2]};
    const auto corner = [&](float su, float sv, float sw) -> std::array<float, 3> {
        return {center[0] + pU[0] * su + pV[0] * sv + pW[0] * sw,
                center[1] + pU[1] * su + pV[1] * sv + pW[1] * sw,
                center[2] + pU[2] * su + pV[2] * sv + pW[2] * sw};
    };
    const std::array<float, 3> c000 = corner(-1, -1, -1), c100 = corner(1, -1, -1);
    const std::array<float, 3> c110 = corner(1, 1, -1), c010 = corner(-1, 1, -1);
    const std::array<float, 3> c001 = corner(-1, -1, 1), c101 = corner(1, -1, 1);
    const std::array<float, 3> c111 = corner(1, 1, 1), c011 = corner(-1, 1, 1);
    const std::array<float, 3> negU{-uAxis[0], -uAxis[1], -uAxis[2]};
    const std::array<float, 3> negV{-vAxis[0], -vAxis[1], -vAxis[2]};
    const std::array<float, 3> negW{-wAxis[0], -wAxis[1], -wAxis[2]};
    emitQuadFace(c100, c110, c111, c101, uAxis, uv, tint, useAtlas, fracture, output);
    emitQuadFace(c001, c011, c010, c000, negU, uv, tint, useAtlas, fracture, output);
    emitQuadFace(c010, c011, c111, c110, vAxis, uv, tint, useAtlas, fracture, output);
    emitQuadFace(c001, c000, c100, c101, negV, uv, tint, useAtlas, fracture, output);
    emitQuadFace(c001, c101, c111, c011, wAxis, uv, tint, useAtlas, fracture, output);
    emitQuadFace(c100, c000, c010, c110, negW, uv, tint, useAtlas, fracture, output);
}

size_t estimateShellBlocks(std::span<const render::ModelCube> cubes, float step) {
    size_t total = 0;
    for (const render::ModelCube& cube : cubes) {
        const int nx = std::clamp(static_cast<int>(std::lround(length3(cube.axisU) / step)), 1, 8);
        const int ny = std::clamp(static_cast<int>(std::lround(length3(cube.axisV) / step)), 1, 8);
        const int nz = std::clamp(static_cast<int>(std::lround(length3(cube.axisW) / step)), 1, 8);
        const int inner = (nx >= 3 && ny >= 3 && nz >= 3) ? (nx - 2) * (ny - 2) * (nz - 2) : 0;
        total += static_cast<size_t>(nx * ny * nz - inner);
    }
    return total;
}

std::array<float, 3> rgbFromPacked(uint32_t packed) {
    constexpr float inv = 1.0f / 255.0f;
    return {static_cast<float>((packed >> 16U) & 0xffU) * inv,
            static_cast<float>((packed >> 8U) & 0xffU) * inv,
            static_cast<float>(packed & 0xffU) * inv};
}

} // namespace

void DeathDissolve::spawnFromModelLocked(uint64_t world, uint64_t seedKey, uint64_t runtimeId,
    const CachedModel& model, Clock::time_point now) {
    if (bursts.size() == maximumBursts) bursts.pop_front();
    Burst burst{};
    burst.runtimeId = runtimeId;
    burst.actor = model.actor;
    burst.born = now;

    std::array<float, 4> screenRect{1.0f, 1.0f, 0.0f, 0.0f};
    std::array<float, 3> minWorld{1e30f, 1e30f, 1e30f};
    std::array<float, 3> maxWorld{-1e30f, -1e30f, -1e30f};
    float sumU = 0.0f, sumV = 0.0f;
    size_t projectedCount = 0;

    const auto touchVertex = [&](const std::array<float, 3>& p) {
        for (size_t axis = 0; axis < 3; ++axis) {
            minWorld[axis] = std::min(minWorld[axis], p[axis]);
            maxWorld[axis] = std::max(maxWorld[axis], p[axis]);
        }
        float u = 0.0f, v = 0.0f;
        if (projectPoint(p, model.captureEye, model.captureMatrix, u, v)) {
            screenRect[0] = std::min(screenRect[0], u);
            screenRect[1] = std::min(screenRect[1], v);
            screenRect[2] = std::max(screenRect[2], u);
            screenRect[3] = std::max(screenRect[3], v);
            sumU += u;
            sumV += v;
            ++projectedCount;
        }
    };
    for (const render::ModelTriangle& tri : model.triangles) {
        touchVertex(tri.a);
        touchVertex(tri.b);
        touchVertex(tri.c);
    }
    if (model.triangles.empty()) {
        for (const render::ModelCube& cube : model.cubes) {
            touchVertex(cube.origin);
            touchVertex({cube.origin[0] + cube.axisU[0] + cube.axisV[0] + cube.axisW[0],
                         cube.origin[1] + cube.axisU[1] + cube.axisV[1] + cube.axisW[1],
                         cube.origin[2] + cube.axisU[2] + cube.axisV[2] + cube.axisW[2]});
        }
    }
    screenRect[0] = std::clamp(screenRect[0], 0.0f, 1.0f);
    screenRect[1] = std::clamp(screenRect[1], 0.0f, 1.0f);
    screenRect[2] = std::clamp(screenRect[2], 0.0f, 1.0f);
    screenRect[3] = std::clamp(screenRect[3], 0.0f, 1.0f);

    const bool historyFresh = model.frameId != 0 && model.frameId + 1 >= historyFrameId;
    const bool rectValid = projectedCount >= 3 &&
        (screenRect[2] - screenRect[0]) >= 0.008f && (screenRect[3] - screenRect[1]) >= 0.008f;
    if (historyFresh && rectValid) {
        burst.hasAtlas = true;
        burst.atlasSlot = nextAtlasSlot;
        nextAtlasSlot = (nextAtlasSlot + 1) % atlasSlots;
        pendingCaptures.push_back({burst.atlasSlot, screenRect});
    }

    const float centerU = projectedCount > 0 ? (sumU / static_cast<float>(projectedCount)) : 0.5f;
    const float centerV = projectedCount > 0 ? (sumV / static_cast<float>(projectedCount)) : 0.5f;
    const std::array<float, 3> modelCenter{
        0.5f * (minWorld[0] + maxWorld[0]),
        0.5f * (minWorld[1] + maxWorld[1]),
        0.5f * (minWorld[2] + maxWorld[2])
    };
    const float modelMinY = minWorld[1];
    const float modelSpanY = std::max(maxWorld[1] - minWorld[1], 0.25f);

    const auto sampleTriUv = [&](const std::array<float, 3>& pt) -> std::array<float, 2> {
        if (!burst.hasAtlas) return {0.5f, 0.5f};
        float u = centerU, v = centerV;
        if (!projectPoint(pt, model.captureEye, model.captureMatrix, u, v)) {
            u = centerU;
            v = centerV;
        }
        return mapAtlasUv(burst.atlasSlot, screenRect, u, v);
    };
    const auto sampleBlockUv = [&](const std::array<float, 3>& pt) -> std::array<float, 2> {
        if (!burst.hasAtlas) return {0.5f, 0.5f};
        float u = centerU, v = centerV;
        if (projectPoint(pt, model.captureEye, model.captureMatrix, u, v)) {
            u += (centerU - u) * uvInwardPull;
            v += (centerV - v) * uvInwardPull;
        } else {
            u = centerU;
            v = centerV;
        }
        return mapAtlasUv(burst.atlasSlot, screenRect, u, v);
    };

    burst.frozen.reserve(model.triangles.size());
    for (const render::ModelTriangle& tri : model.triangles) {
        burst.frozen.push_back({tri.a, tri.b, tri.c, triNormal(tri.a, tri.b, tri.c),
            sampleTriUv(tri.a), sampleTriUv(tri.b), sampleTriUv(tri.c)});
    }

    std::vector<render::ModelCube> sourceCubes = model.cubes;
    if (sourceCubes.empty() && !model.triangles.empty()) {
        sourceCubes.push_back({
            minWorld,
            {std::max(maxWorld[0] - minWorld[0], 0.2f), 0.0f, 0.0f},
            {0.0f, std::max(maxWorld[1] - minWorld[1], 0.2f), 0.0f},
            {0.0f, 0.0f, std::max(maxWorld[2] - minWorld[2], 0.2f)}
        });
    }

    float step = baseVoxelStep;
    const size_t estimated = estimateShellBlocks(sourceCubes, step);
    if (estimated > maxBlocksPerBurst) {
        step = std::clamp(baseVoxelStep * std::cbrt(static_cast<float>(estimated) / 200.0f),
            baseVoxelStep, maxVoxelStep);
    }

    uint64_t seed = mix(world ^ seedKey);
    burst.blocks.reserve(std::min(estimated, maxBlocksPerBurst));
    for (const render::ModelCube& cube : sourceCubes) {
        const float lenU = length3(cube.axisU);
        const float lenV = length3(cube.axisV);
        const float lenW = length3(cube.axisW);
        const std::array<float, 3> uHat = normalized3(cube.axisU, {1.0f, 0.0f, 0.0f});
        const std::array<float, 3> vHat = normalized3(cube.axisV, {0.0f, 1.0f, 0.0f});
        const std::array<float, 3> wHat = normalized3(cube.axisW, {0.0f, 0.0f, 1.0f});
        const int nx = std::clamp(static_cast<int>(std::lround(lenU / step)), 1, 8);
        const int ny = std::clamp(static_cast<int>(std::lround(lenV / step)), 1, 8);
        const int nz = std::clamp(static_cast<int>(std::lround(lenW / step)), 1, 8);
        const std::array<float, 3> half{
            std::max(lenU / static_cast<float>(nx) * blockGapScale, 0.025f),
            std::max(lenV / static_cast<float>(ny) * blockGapScale, 0.025f),
            std::max(lenW / static_cast<float>(nz) * blockGapScale, 0.025f)
        };
        const int totalCells = nx * ny * nz;
        for (int flat = 0; flat < totalCells && burst.blocks.size() < maxBlocksPerBurst; ++flat) {
            const int ix = flat % nx;
            const int iy = (flat / nx) % ny;
            const int iz = flat / (nx * ny);
            const bool interior = nx >= 3 && ny >= 3 && nz >= 3 &&
                ix > 0 && ix + 1 < nx && iy > 0 && iy + 1 < ny && iz > 0 && iz + 1 < nz;
            if (interior) continue;
            const float fu = (static_cast<float>(ix) + 0.5f) / static_cast<float>(nx);
            const float fv = (static_cast<float>(iy) + 0.5f) / static_cast<float>(ny);
            const float fw = (static_cast<float>(iz) + 0.5f) / static_cast<float>(nz);
            const std::array<float, 3> center{
                cube.origin[0] + cube.axisU[0] * fu + cube.axisV[0] * fv + cube.axisW[0] * fw,
                cube.origin[1] + cube.axisU[1] * fu + cube.axisV[1] * fv + cube.axisW[1] * fw,
                cube.origin[2] + cube.axisU[2] * fu + cube.axisV[2] * fv + cube.axisW[2] * fw
            };
            const std::array<float, 2> uv = sampleBlockUv(center);
            seed = mix(seed);
            const float r0 = unitFloat(seed);
            seed = mix(seed);
            const float r1 = unitFloat(seed);
            seed = mix(seed);
            const float r2 = unitFloat(seed);
            seed = mix(seed);
            const float r3 = unitFloat(seed);
            const std::array<float, 3> outward = normalized3(
                {center[0] - modelCenter[0], (center[1] - modelCenter[1]) * 0.25f, center[2] - modelCenter[2]},
                {std::cos(r0 * 6.283185f), 0.1f, std::sin(r0 * 6.283185f)});
            const float radialSpeed = 0.25f + 0.75f * r0;
            const float riseSpeed = 0.90f + 0.95f * r1;
            const float heightNorm = std::clamp((center[1] - modelMinY) / modelSpanY, 0.0f, 1.0f);
            const float delay = (1.0f - heightNorm) * 0.20f + r2 * 0.14f;
            const float duration = 1.05f + 0.35f * r3;
            const std::array<float, 3> spin{
                (r0 - 0.5f) * 6.4f, (r1 - 0.5f) * 6.4f, (r2 - 0.5f) * 6.4f
            };
            burst.blocks.push_back({
                center, half, uHat, vHat, wHat, uv,
                {outward[0] * radialSpeed, riseSpeed, outward[2] * radialSpeed},
                spin, delay, duration, r3 * 6.283185f, 0.08f + 0.18f * r0
            });
        }
    }
    bursts.push_back(std::move(burst));
}

void DeathDissolve::appendMeshes(uint64_t world, const std::array<float, 3>& eye, Clock::time_point now,
    std::vector<render::DissolveVertex>& output) const {
    std::lock_guard lock(mutex);
    if (!active || revision != world) return;
    const std::array<float, 3> glowRgb = rgbFromPacked(rgb);
    const float glowFactor = std::clamp(static_cast<float>(glowPercent) / 100.0f, 0.0f, 2.0f);
    const float holdSeconds = std::chrono::duration<float>(holdDuration).count();

    for (const Burst& burst : bursts) {
        const Clock::duration age = now - burst.born;
        if (age < Clock::duration::zero() || age >= totalLifetime) continue;
        const float elapsed = std::chrono::duration<float>(age).count();
        const float useAtlas = burst.hasAtlas ? 1.0f : 0.0f;

        if (elapsed < holdSeconds && !burst.frozen.empty()) {
            const float crackRamp = std::clamp((elapsed - holdSeconds * 0.75f) / (holdSeconds * 0.25f), 0.0f, 1.0f);
            const float fracture = crackRamp * 0.14f * glowFactor;
            const std::array<float, 4> tint{glowRgb[0], glowRgb[1], glowRgb[2], 1.0f};
            for (const FrozenTriangle& tri : burst.frozen) {
                const std::array<float, 3> a{tri.a[0] - eye[0], tri.a[1] - eye[1], tri.a[2] - eye[2]};
                const std::array<float, 3> b{tri.b[0] - eye[0], tri.b[1] - eye[1], tri.b[2] - eye[2]};
                const std::array<float, 3> c{tri.c[0] - eye[0], tri.c[1] - eye[1], tri.c[2] - eye[2]};
                output.push_back({a, tri.normal, tri.uvA, tint, useAtlas, fracture});
                output.push_back({b, tri.normal, tri.uvB, tint, useAtlas, fracture});
                output.push_back({c, tri.normal, tri.uvC, tint, useAtlas, fracture});
            }
            continue;
        }

        const float shatterElapsed = std::max(0.0f, elapsed - holdSeconds);
        for (const VoxelBlock& block : burst.blocks) {
            const float flyTime = shatterElapsed - block.detachDelay;
            if (flyTime <= 0.0f) {
                const std::array<float, 3> rel{
                    block.center[0] - eye[0], block.center[1] - eye[1], block.center[2] - eye[2]};
                const float fracture = (elapsed < holdSeconds ? 0.0f : 0.22f) * glowFactor;
                emitCube(rel, block.halfSize, block.axisU, block.axisV, block.axisW, block.uv,
                    {glowRgb[0], glowRgb[1], glowRgb[2], 1.0f}, useAtlas, fracture, output);
                continue;
            }
            const float t = flyTime / block.flightDuration;
            if (t >= 1.0f) continue;
            const float easeOut = 1.0f - (1.0f - t) * (1.0f - t);
            const float rise = (0.55f * t + 1.35f * t * t) * block.velocity[1];
            const float swirlAngle = block.swirlPhase + t * 3.8f;
            const float driftX = block.velocity[0] * easeOut + std::cos(swirlAngle) * block.swirlAmp * t;
            const float driftZ = block.velocity[2] * easeOut + std::sin(swirlAngle) * block.swirlAmp * t;
            const std::array<float, 3> rel{
                block.center[0] - eye[0] + driftX,
                block.center[1] - eye[1] + rise,
                block.center[2] - eye[2] + driftZ
            };
            const float shrinkT = std::clamp((t - 0.30f) / 0.70f, 0.0f, 1.0f);
            const float scale = 1.0f - 0.85f * (shrinkT * shrinkT * (3.0f - 2.0f * shrinkT));
            const float alpha = std::clamp(1.0f - t * t, 0.0f, 1.0f);
            const float rx = block.spinRate[0] * flyTime;
            const float ry = block.spinRate[1] * flyTime;
            const float rz = block.spinRate[2] * flyTime;
            const std::array<float, 3> half{
                block.halfSize[0] * scale, block.halfSize[1] * scale, block.halfSize[2] * scale};
            const std::array<float, 3> rU = rotateEuler(block.axisU, rx, ry, rz);
            const std::array<float, 3> rV = rotateEuler(block.axisV, rx, ry, rz);
            const std::array<float, 3> rW = rotateEuler(block.axisW, rx, ry, rz);
            const float fracture = std::clamp((0.12f + 0.42f * t) * glowFactor, 0.0f, 0.85f);
            emitCube(rel, half, rU, rV, rW, block.uv,
                {glowRgb[0], glowRgb[1], glowRgb[2], alpha}, useAtlas, fracture, output);
        }
    }
}

}
