#include "ChunkGrid.h"
#include <algorithm>
#include <cassert>
#include <cmath>

namespace infinite {
namespace {
using Point = ChunkGrid::Point;
using Style = ChunkGrid::Style;
constexpr const char* modes[] = {"both", "surface", "wire"};
constexpr const char* styles[] = {"mesh", "boundary", "current"};
constexpr std::chrono::milliseconds lifetime(250);
constexpr int32_t meshStep = 4;

int32_t sectionAt(float coordinate) {
    return static_cast<int32_t>(std::floor(coordinate / ChunkGrid::edge));
}

void vector(cJSON& parent, const char* key, Point base, Point delta) {
    cJSON* point = cJSON_AddObjectToObject(&parent, key);
    cJSON_AddNumberToObject(point, "x", base.x + delta.x);
    cJSON_AddNumberToObject(point, "y", base.y + delta.y);
    cJSON_AddNumberToObject(point, "z", base.z + delta.z);
}

Json unavailable(const char* reason) {
    Json result = object();
    cJSON_AddFalseToObject(result.get(), "ready");
    setString(result.get(), "reason", reason);
    return result;
}
}

// Relative to the current section. Script pages and the GPU share the same order and corner ownership.
const std::array<ChunkGrid::Segment, ChunkGrid::count>& ChunkGrid::segments() {
    static const std::array<Segment, count> lines = [] {
        std::array<Segment, count> result{};
        size_t next = 0;
        for (int32_t x = low; x <= high; x += edge) {
            for (int32_t z = low; z <= high; z += meshStep) {
                Style style = z % edge == 0 ? Style::Boundary : Style::Mesh;
                if ((x == 0 || x == edge) && (z == 0 || z == edge)) style = Style::Current;
                result[next] = {{x, low, z}, {x, high, z}, style};
                ++next;
            }
        }
        for (int32_t z = low; z <= high; z += edge) {
            for (int32_t x = low; x <= high; x += meshStep) {
                if (x % edge == 0) continue;
                result[next] = {{x, low, z}, {x, high, z}, Style::Mesh};
                ++next;
            }
        }
        for (int32_t y = low; y <= high; y += meshStep) {
            const Style style = y % edge == 0 ? Style::Boundary : Style::Mesh;
            for (int32_t x = low; x <= high; x += edge) {
                result[next] = {{x, y, low}, {x, y, high}, style};
                ++next;
            }
            for (int32_t z = low; z <= high; z += edge) {
                result[next] = {{low, y, z}, {high, y, z}, style};
                ++next;
            }
        }
        assert(next == count);
        return result;
    }();
    return lines;
}

void ChunkGrid::setEnabled(bool enable) {
    std::lock_guard lock(mutex);
    active = enable;
    latest.reset();
    error.clear();
    ++generation;
}

void ChunkGrid::failed(uint64_t expected, const std::string& message) {
    std::lock_guard lock(mutex);
    if (generation != expected) return;
    active = false;
    latest.reset();
    error = message;
    ++generation;
}

Json ChunkGrid::status() const {
    std::lock_guard lock(mutex);
    Json result = object();
    cJSON_AddTrueToObject(result.get(), "ready");
    cJSON_AddBoolToObject(result.get(), "enabled", active.load());
    setString(result.get(), "mode", modes[static_cast<size_t>(mode)]);
    if (!error.empty()) setString(result.get(), "error", error);
    return result;
}

Json ChunkGrid::configure(std::string_view value) {
    const auto found = std::find(std::begin(modes), std::end(modes), value);
    const bool accepted = found != std::end(modes);
    if (accepted) {
        std::lock_guard lock(mutex);
        const Mode next = static_cast<Mode>(found - std::begin(modes));
        if (next != mode) ++generation;
        mode = next;
    }
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "accepted", accepted);
    return result;
}

Json ChunkGrid::schema() {
    constexpr const char* labels[] = {"地表和线框", "仅地表", "仅线框"};
    static_assert(std::size(labels) == std::size(modes));
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    cJSON* field = cJSON_CreateObject();
    cJSON_AddItemToArray(fields.get(), field);
    setString(field, "key", "mode");
    setString(field, "label", "区块显示模式");
    setString(field, "type", "choice");
    setString(field, "default", modes[static_cast<size_t>(defaultMode)]);
    cJSON* options = cJSON_AddArrayToObject(field, "choices");
    for (size_t index = 0; index < std::size(modes); ++index) {
        cJSON* option = cJSON_CreateObject();
        cJSON_AddItemToArray(options, option);
        setString(option, "value", modes[index]);
        setString(option, "label", labels[index]);
    }
    return fields;
}

void ChunkGrid::observe(uint64_t world, const std::array<float, 3>& position) {
    const Point center{sectionAt(position[0]), sectionAt(position[1]), sectionAt(position[2])};
    std::lock_guard lock(mutex);
    if (!active) return;
    latest = Frame{center, world, generation, Clock::now(), mode};
}

void ChunkGrid::leave() {
    std::lock_guard lock(mutex);
    if (latest) ++generation;
    latest.reset();
}

std::optional<ChunkGrid::Frame> ChunkGrid::frame(uint64_t world) const {
    std::lock_guard lock(mutex);
    if (!latest || latest->world != world || Clock::now() - latest->time > lifetime) return {};
    return Frame{latest->section, world, generation, latest->time, mode};
}

Json ChunkGrid::page(uint64_t world, const cJSON& args) const {
    const size_t offset = cJSON_GetArrayItem(&args, 1)->valueint;
    const size_t limit = cJSON_GetArrayItem(&args, 2)->valueint;
    const cJSON* expected = cJSON_GetArrayItem(&args, 3);
    if (!enabled()) return unavailable("chunk_grid_disabled");
    const std::optional<Frame> sample = frame(world);
    if (!sample) return unavailable("chunk_grid_pending");
    const Point center = sample->section;
    const Point origin{center.x * edge, center.y * edge, center.z * edge};
    const size_t modeIndex = static_cast<size_t>(sample->mode);
    const std::string revision = std::to_string(world) + "." + std::to_string(sample->generation) + "." +
        std::to_string(center.x) + "." + std::to_string(center.y) + "." + std::to_string(center.z) + "." + std::to_string(modeIndex);
    if (cJSON_IsString(expected) && revision != expected->valuestring) return unavailable("chunk_grid_changed");
    const size_t total = sample->mode == Mode::Surface ? 0 : count;
    const size_t end = std::min(offset + limit, total);
    const std::chrono::milliseconds age = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - sample->time);
    Json result = object();
    cJSON_AddTrueToObject(result.get(), "ready");
    setString(result.get(), "worldRevision", std::to_string(world));
    setString(result.get(), "revision", revision);
    setString(result.get(), "mode", modes[modeIndex]);
    cJSON_AddNumberToObject(result.get(), "ageMs", age.count());
    vector(*result, "section", {}, center);
    vector(*result, "minimum", origin, {low, low, low});
    vector(*result, "maximum", origin, {high, high, high});
    cJSON_AddNumberToObject(result.get(), "total", total);
    if (limit && end < total) cJSON_AddNumberToObject(result.get(), "next", end);
    else cJSON_AddNullToObject(result.get(), "next");
    cJSON* lines = cJSON_AddArrayToObject(result.get(), "lines");
    for (size_t index = offset; index < end; ++index) {
        const Segment& line = segments()[index];
        Json row = object();
        vector(*row, "from", origin, line.from);
        vector(*row, "to", origin, line.to);
        setString(row.get(), "style", styles[static_cast<size_t>(line.style)]);
        cJSON_AddItemToArray(lines, row.release());
    }
    const std::optional<Frame> current = frame(world);
    if (!current || current->generation != sample->generation || current->section != center)
        return unavailable("chunk_grid_expired");
    return result;
}

}
