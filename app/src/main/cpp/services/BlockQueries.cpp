#include "BlockQueries.h"
#include <charconv>
#include <cmath>

namespace infinite {
namespace {
bool integer(const cJSON* value, int32_t minimum, int32_t maximum) {
    return cJSON_IsNumber(value) && value->valuedouble >= minimum && value->valuedouble <= maximum &&
        std::floor(value->valuedouble) == value->valuedouble;
}
}

int BlockQueries::property(std::string_view name) {
    for (size_t index = 0; index < properties.size(); ++index)
        if (name == properties[index]) return static_cast<int>(index);
    return -1;
}

bool BlockQueries::supports(std::string_view name) {
    return name == "requestBlockAtOffset" || name == "requestBlockState" || name == "requestBlockBatch" ||
        name == "requestBlockDetails" || name == "requestWorldBlockBatch" || name == "readScriptEnvironment" ||
        name == "requestBlockRay" || name == "requestRegionBlocks" || name == "requestColumnBatch" ||
        name == "requestSurfaceBatch" || name == "requestStandingColumns";
}

std::optional<uint64_t> BlockQueries::revision(std::string_view text) {
    if (text.empty() || text.front() < '1' || text.front() > '9') return std::nullopt;
    uint64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) return std::nullopt;
    return value;
}

bool BlockQueries::validArguments(std::string_view name, const cJSON* args) {
    if (!cJSON_IsArray(args)) return false;
    const auto size = cJSON_GetArraySize(args);
    if (name == "requestRegionBlocks") {
        if (size != 10) return false;
        int volume = 1;
        for (int axis = 0; axis < 3; ++axis) {
            const auto* low = cJSON_GetArrayItem(args, axis + 1);
            const auto* high = cJSON_GetArrayItem(args, axis + 4);
            const auto minimum = axis == 1 ? -2048 : -30'000'000;
            const auto maximum = axis == 1 ? 2047 : 30'000'000;
            if (!integer(low, minimum, maximum) || !integer(high, minimum, maximum)) return false;
            const auto side = high->valueint - low->valueint + 1;
            if (side < 1 || side > 16) return false;
            volume *= side;
        }
        const auto* world = cJSON_GetArrayItem(args, 9);
        return integer(cJSON_GetArrayItem(args, 7), 0, volume - 1) &&
            integer(cJSON_GetArrayItem(args, 8), 1, 64) && cJSON_IsString(world) && revision(world->valuestring).has_value();
    }
    if (name == "requestStandingColumns") {
        if (size != 3) return false;
        const auto* world = cJSON_GetArrayItem(args, 2);
        if (!cJSON_IsString(world)) return false;
        const bool absolute = std::string_view(world->valuestring) != "0";
        if (absolute && !revision(world->valuestring)) return false;
        const auto* packed = cJSON_GetArrayItem(args, 1);
        if (!cJSON_IsString(packed) || textLength(packed->valuestring) > 256) return false;
        const auto points = Json(cJSON_Parse(packed->valuestring), cJSON_Delete);
        if (!cJSON_IsArray(points.get())) return false;
        const auto count = cJSON_GetArraySize(points.get());
        if (count < 3 || count > 24 || count % 3) return false;
        for (int index = 0; index < count; ++index) {
            const int limit = absolute ? (index % 3 == 1 ? 4096 : 30'000'000) : 8;
            if (!integer(cJSON_GetArrayItem(points.get(), index), -limit, limit)) return false;
        }
        return true;
    }
    if (name == "requestColumnBatch" || name == "requestSurfaceBatch") {
        const bool surface = name == "requestSurfaceBatch";
        if (size != (surface ? 3 : 2)) return false;
        bool absolute = false;
        if (surface) {
            const auto* world = cJSON_GetArrayItem(args, 2);
            if (!cJSON_IsString(world)) return false;
            absolute = std::string_view(world->valuestring) != "0";
            if (absolute && !revision(world->valuestring)) return false;
        }
        const auto* packed = cJSON_GetArrayItem(args, 1);
        if (!cJSON_IsString(packed) || textLength(packed->valuestring) > 256) return false;
        const auto points = Json(cJSON_Parse(packed->valuestring), cJSON_Delete);
        if (!cJSON_IsArray(points.get())) return false;
        const auto stride = surface ? 3 : 2;
        const auto count = cJSON_GetArraySize(points.get());
        if (count < stride || count > stride * 8 || count % stride) return false;
        for (int index = 0; index < count; ++index) {
            const auto* value = cJSON_GetArrayItem(points.get(), index);
            if (surface && index % 3 == 1) {
                if (!integer(value, 4096, 4096) && !(absolute && integer(value, -2048, 2047))) return false;
            } else {
                const auto limit = absolute ? 30'000'000 : 8;
                if (!integer(value, -limit, limit)) return false;
            }
        }
        return true;
    }
    if (name == "requestBlockRay") {
        if (size != 7) return false;
        std::array<double, 6> coordinates;
        for (size_t index = 0; index < coordinates.size(); ++index) {
            const auto* value = cJSON_GetArrayItem(args, index + 1);
            const auto limit = index % 3 == 1 ? 4096 : 30'000'000;
            if (!cJSON_IsNumber(value) || !std::isfinite(value->valuedouble) || std::abs(value->valuedouble) > limit) return false;
            coordinates[index] = value->valuedouble;
        }
        const auto length = std::hypot(coordinates[3] - coordinates[0], coordinates[4] - coordinates[1], coordinates[5] - coordinates[2]);
        return length > 0 && length <= 16;
    }
    if (name == "requestBlockAtOffset" || name == "readScriptEnvironment" || name == "requestBlockState") {
        const auto state = name == "requestBlockState";
        if (size != (state ? 5 : 4)) return false;
        for (int index = 1; index <= 3; ++index)
            if (!integer(cJSON_GetArrayItem(args, index), -8, 8)) return false;
        const auto* value = cJSON_GetArrayItem(args, 4);
        return !state || (cJSON_IsString(value) && property(value->valuestring) >= 0);
    }
    const bool absolute = name == "requestWorldBlockBatch";
    if (size != (absolute ? 4 : name == "requestBlockDetails" ? 3 : 2)) return false;
    const auto* text = cJSON_GetArrayItem(args, 1);
    if (!cJSON_IsString(text)) return false;
    const auto length = textLength(text->valuestring);
    if (length < 7 || length > 256) return false;
    const auto points = Json(cJSON_Parse(text->valuestring), cJSON_Delete);
    if (!cJSON_IsArray(points.get())) return false;
    const auto count = cJSON_GetArraySize(points.get());
    if (count < 3 || count > 24 || count % 3) return false;
    if (name != "requestBlockBatch") {
        const auto* fields = cJSON_GetArrayItem(args, 2);
        if (!integer(fields, 0, 0x1ffff) || ((fields->valueint & 0x8000) && count != 3)) return false;
    }
    if (absolute) {
        const auto* value = cJSON_GetArrayItem(args, 3);
        if (!cJSON_IsString(value) || !revision(value->valuestring)) return false;
    }
    for (int index = 0; index < count; ++index) {
        const auto limit = absolute ? (index % 3 == 1 ? 4096 : 30'000'000) : 8;
        if (!integer(cJSON_GetArrayItem(points.get(), index), -limit, limit)) return false;
    }
    return true;
}

}
