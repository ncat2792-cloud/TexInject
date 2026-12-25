#include "PlayerEnvironment.h"
#include "BlockData.h"
#include "generated/Layout.h"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace infinite::game {
namespace {
constexpr size_t maxReadsPerTick = 16384;
constexpr std::chrono::milliseconds tickBudget{3};
constexpr int32_t subchunkHeight = 16;

ContainerEsp::Kind classifyLegacy(const void* block, std::unordered_map<const void*, ContainerEsp::Kind>& cache) {
    if (!block) return ContainerEsp::Kind::None;
    const void* legacy = field<const void*>(block, abi::PlayerEnvironment_blockLegacy);
    if (!legacy) return ContainerEsp::Kind::None;
    const auto found = cache.find(legacy);
    if (found != cache.end()) return found->second;
    const std::string_view name = blockName(legacy);
    const ContainerEsp::Kind kind = name.empty() ? ContainerEsp::Kind::None : ContainerEsp::classify(name);
    cache.emplace(legacy, kind);
    return kind;
}

bool paletteUniformNonContainer(const void* palette, uintptr_t uniformTable,
                                std::unordered_map<const void*, ContainerEsp::Kind>& cache) {
    if (!palette || field<uintptr_t>(palette, 0) != uniformTable) return false;
    const void* uniformBlock = field<const void*>(palette, abi::Surface_uniformBlock);
    return classifyLegacy(uniformBlock, cache) == ContainerEsp::Kind::None;
}

bool subchunkSkippable(const void* loadedChunk, int32_t sectionIndex, uintptr_t uniformTable,
                       std::unordered_map<const void*, ContainerEsp::Kind>& cache) {
    if (!uniformTable || !loadedChunk || sectionIndex < 0) return false;
    const auto* begin = field<const unsigned char*>(loadedChunk, abi::Surface_sectionsBegin);
    const auto* end = field<const unsigned char*>(loadedChunk, abi::Surface_sectionsEnd);
    const int32_t count = begin == end ? 0 : static_cast<int32_t>((end - begin) / abi::Surface_sectionStride);
    if (sectionIndex >= count) return false;
    const unsigned char* section = begin + sectionIndex * abi::Surface_sectionStride;
    const void* primary = field<const void*>(section, abi::Surface_primaryPalette);
    if (!paletteUniformNonContainer(primary, uniformTable, cache)) return false;
    const void* extra = field<const void*>(section, abi::Surface_extraPalette);
    return !extra || paletteUniformNonContainer(extra, uniformTable, cache);
}
} // namespace

void PlayerEnvironment::scanContainers(void* player, void* client, const BlockEntities& entities,
                                       ContainerEsp& esp, uint64_t world,
                                       std::unordered_map<const void*, ContainerEsp::Kind>& legacyCache) const {
    if (!ready(Kind::Spatial) || !ready(Kind::Blocks)) return;
    const Location pos = locate(player);
    void* dim = reinterpret_cast<void*(*)(void*)>(dimension)(player);
    const BlockSource source = openBlocks(client, dim);
    if (source.error) return;

    const ContainerEsp::Clock::time_point now = ContainerEsp::Clock::now();
    if (!esp.prepareSweep(world, pos.feet.x, pos.feet.y, pos.feet.z, source.minimum, source.maximum, now)) return;

    const ContainerEsp::SweepPlan plan = esp.currentSweep();
    using ReadBlock = const void*(*)(void*, const BlockPos*);
    const ReadBlock read = reinterpret_cast<ReadBlock>(getBlock);
    const ContainerEsp::Clock::time_point deadline = now + tickBudget;
    const bool pairReadable = entities.ready();

    std::vector<ContainerEsp::Sample> found;
    size_t reads = 0;

    auto recordBlock = [&](int32_t x, int32_t y, int32_t z) {
        const BlockPos target{x, y, z};
        const void* block = read(source.source, &target);
        ++reads;
        const ContainerEsp::Kind kind = classifyLegacy(block, legacyCache);
        if (kind == ContainerEsp::Kind::None) return;
        ContainerEsp::Sample sample{x, y, z, kind};
        if (kind == ContainerEsp::Kind::Chest && pairReadable) {
            const std::optional<chest::Pair> pair = entities.chestPair(source.source, {x, y, z});
            if (pair && pair->partner) {
                sample.hasPartner = true;
                sample.partnerX = (*pair->partner)[0];
                sample.partnerY = (*pair->partner)[1];
                sample.partnerZ = (*pair->partner)[2];
            }
        }
        found.push_back(sample);
    };

    bool haveChunk = false;
    int32_t lastChunkX = 0, lastChunkZ = 0;
    const void* loadedChunk = nullptr;

    auto resolveChunk = [&](int32_t x, int32_t z) -> const void* {
        const int32_t cx = chunk(x);
        const int32_t cz = chunk(z);
        if (haveChunk && cx == lastChunkX && cz == lastChunkZ) return loadedChunk;
        haveChunk = true;
        lastChunkX = cx;
        lastChunkZ = cz;
        const BlockPos top{x, source.maximum - 1, z};
        read(source.source, &top);
        const void* control = field<const void*>(source.source, abi::PlayerEnvironment_sourceChunkControl);
        const void* loaded = field<const void*>(source.source, abi::PlayerEnvironment_sourceChunk);
        const bool valid = field<int32_t>(source.source, abi::PlayerEnvironment_sourceChunkX) == cx &&
            field<int32_t>(source.source, abi::PlayerEnvironment_sourceChunkZ) == cz &&
            control && field<int64_t>(control, 8) >= 0 && loaded &&
            field<void*>(loaded, abi::PlayerEnvironment_chunkDimension) == dim;
        loadedChunk = valid ? loaded : nullptr;
        return loadedChunk;
    };

    const int64_t radiusSq = static_cast<int64_t>(plan.radius) * plan.radius;
    auto scanColumn = [&](int32_t x, int32_t z) {
        const int64_t dx = static_cast<int64_t>(x) - plan.centerX;
        const int64_t dz = static_cast<int64_t>(z) - plan.centerZ;
        const int64_t horizSq = dx * dx + dz * dz;
        if (horizSq > radiusSq) return;
        const void* chunkPtr = resolveChunk(x, z);
        if (!chunkPtr) return;
        const int32_t dyMax = static_cast<int32_t>(std::sqrt(static_cast<double>(radiusSq - horizSq)));
        const int32_t colMinY = std::max(plan.minY, plan.centerY - dyMax);
        const int32_t colMaxY = std::min(plan.maxY, plan.centerY + dyMax);
        int32_t y = colMinY;
        while (y <= colMaxY) {
            const int32_t offset = y - source.minimum;
            const int32_t sectionIndex = offset / subchunkHeight;
            const int32_t sectionTop = std::min(colMaxY, source.minimum + (sectionIndex + 1) * subchunkHeight - 1);
            if (subchunkSkippable(chunkPtr, sectionIndex, uniformPaletteTable, legacyCache)) {
                y = sectionTop + 1;
                continue;
            }
            for (; y <= sectionTop; ++y) recordBlock(x, y, z);
        }
    };

    int32_t x = plan.nextX;
    int32_t z = plan.nextZ;
    while (x <= plan.maxX) {
        scanColumn(x, z);
        ++z;
        if (z > plan.maxZ) {
            z = plan.minZ;
            ++x;
        }
        if (reads >= maxReadsPerTick || ContainerEsp::Clock::now() >= deadline) break;
    }
    const bool completed = x > plan.maxX;
    esp.advanceSweep(world, completed ? plan.minX : x, completed ? plan.minZ : z,
                     std::move(found), completed, ContainerEsp::Clock::now());
}

}
