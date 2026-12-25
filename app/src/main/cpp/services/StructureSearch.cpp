#include "StructureSearch.h"
#include <charconv>
#include <iterator>
#include <limits>
#include <random>

namespace infinite {
namespace {
constexpr int32_t coordinateLimit = 30'000'000;
constexpr int32_t chunkWidth = 16;
constexpr int32_t chunkCenter = chunkWidth / 2;
constexpr size_t maxSeedLength = 20;
constexpr uint32_t regionFactorX = 1'724'254'968;
constexpr uint32_t regionFactorZ = 245'998'635;

struct Placement {
    int32_t spacing;
    uint32_t range;
    uint32_t salt;
};

// Indices are the public structure type IDs used by WebView and QuickJS.
constexpr Placement placements[] = {
    {34, 26, 10'387'312},  // Village
    {24, 16, 20'083'232},  // Ancient city
    {80, 56, 165'745'296}, // Pillager outpost
    {80, 60, 10'387'319},  // Woodland mansion
    {32, 27, 10'387'313},  // Ocean monument
    {4, 2, 16'842'397},    // Buried treasure
    {20, 9, 10'387'313}    // End city
};

bool inRange(const cJSON* value, int32_t low, int32_t high) {
    return cJSON_IsNumber(value) && value->valuedouble == value->valueint &&
        value->valueint >= low && value->valueint <= high;
}

int32_t regionOf(int32_t block, int32_t spacing) {
    const int32_t width = chunkWidth * spacing;
    const int32_t origin = block - chunkCenter;
    int32_t region = origin / width;
    if (origin % width < 0) --region;
    return region;
}

int32_t sampleAxis(std::mt19937& generator, const Placement& rule, int32_t region) {
    const uint32_t first = generator() % rule.range;
    const uint32_t second = generator() % rule.range;
    const int32_t offset = static_cast<int32_t>((first + second) / 2);
    const int32_t chunk = region * rule.spacing + offset;
    return chunk * chunkWidth + chunkCenter;
}

struct Candidate {
    int32_t x;
    int32_t z;
    int32_t regionX;
    int32_t regionZ;
};

Candidate closest(const StructureSearch& request, uint32_t seed) {
    const Placement& rule = placements[request.type];
    const int32_t centerX = regionOf(request.x, rule.spacing);
    const int32_t centerZ = regionOf(request.z, rule.spacing);
    Candidate best{};
    int64_t bestDistance = std::numeric_limits<int64_t>::max();
    for (int32_t rx = centerX - 1; rx <= centerX + 1; ++rx) {
        const uint32_t rowSeed = seed + rule.salt - regionFactorX * static_cast<uint32_t>(rx);
        for (int32_t rz = centerZ - 1; rz <= centerZ + 1; ++rz) {
            const uint32_t regionSeed = rowSeed - regionFactorZ * static_cast<uint32_t>(rz);
            std::mt19937 random(regionSeed);
            const int32_t x = sampleAxis(random, rule, rx);
            const int32_t z = sampleAxis(random, rule, rz);
            const int64_t dx = x - request.x;
            const int64_t dz = z - request.z;
            const int64_t distance = dx * dx + dz * dz;
            if (distance >= bestDistance) continue;
            bestDistance = distance;
            best = {x, z, rx, rz};
        }
    }
    return best;
}
}

std::optional<StructureSearch> StructureSearch::from(const cJSON* arguments) {
    if (!cJSON_IsArray(arguments) || cJSON_GetArraySize(arguments) != 5) return std::nullopt;
    const cJSON* seed = cJSON_GetArrayItem(arguments, 1);
    const cJSON* type = cJSON_GetArrayItem(arguments, 2);
    const cJSON* x = cJSON_GetArrayItem(arguments, 3);
    const cJSON* z = cJSON_GetArrayItem(arguments, 4);
    if (!cJSON_IsString(seed) || !seed->valuestring[0] || textLength(seed->valuestring) > maxSeedLength)
        return std::nullopt;
    if (!inRange(type, 0, std::size(placements) - 1) || !inRange(x, -coordinateLimit, coordinateLimit) ||
        !inRange(z, -coordinateLimit, coordinateLimit)) return std::nullopt;
    return StructureSearch{seed->valuestring, type->valueint, x->valueint, z->valueint};
}

Json StructureSearch::result() const {
    std::string_view decimal = seed;
    if (decimal.starts_with('+') && !decimal.starts_with("+-")) decimal.remove_prefix(1);
    int64_t value;
    const char* end = decimal.data() + decimal.size();
    const std::from_chars_result parsed = std::from_chars(decimal.data(), end, value);
    Json output = object();
    if (parsed.ec != std::errc{} || parsed.ptr != end) {
        cJSON_AddFalseToObject(output.get(), "ready");
        setString(output.get(), "error", "invalid_seed");
        return output;
    }
    const Candidate point = closest(*this, static_cast<uint32_t>(value));
    cJSON_AddTrueToObject(output.get(), "ready");
    cJSON_AddNumberToObject(output.get(), "x", point.x);
    cJSON_AddNumberToObject(output.get(), "z", point.z);
    cJSON_AddNumberToObject(output.get(), "regionX", point.regionX);
    cJSON_AddNumberToObject(output.get(), "regionZ", point.regionZ);
    return output;
}

}
