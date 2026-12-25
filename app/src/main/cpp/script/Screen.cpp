#include "Scripts.h"
#include "game/ActorComponents.h"
#include <algorithm>
#include <charconv>

namespace infinite::script {
namespace {
using Clock = std::chrono::steady_clock;
constexpr std::chrono::milliseconds submitInterval{30};
constexpr int minDuration = 16;
constexpr int maxDuration = 30000;
constexpr size_t labelLimit = 12;
constexpr size_t primitiveLimit = 192;
constexpr size_t screenAxes = 2, worldAxes = 3;
constexpr size_t lineVertices = 2, triangleVertices = 3;
constexpr uint64_t playerFeet = UINT64_MAX;
constexpr std::chrono::milliseconds projectionAge{250};

uint64_t anchorKey(std::string_view text) {
    if (text.empty()) return 0;
    if (text == "player") return playerFeet;
    uint64_t key;
    const char* end = text.data() + text.size();
    const std::from_chars_result parsed = std::from_chars(text.data(), end, key);
    if (parsed.ec != std::errc{} || parsed.ptr != end || key == 0 || key == playerFeet)
        throw Error("script_argument", "无效的绘制锚点");
    return key;
}

using Point = std::array<double, 3>;

std::optional<Point> anchorPosition(uint64_t key, const std::optional<game::PlayerEnvironment::Anchor>& player,
    std::span<const game::PlayerEnvironment::EntityAnchor> entities) {
    if (key == 0) return Point{};
    if (game::actorMap::isRemoteKey(key)) {
        using Anchor = game::PlayerEnvironment::EntityAnchor;
        const std::span<const Anchor>::iterator found = std::ranges::find(entities, key, &Anchor::key);
        if (found == entities.end()) return {};
        return Point{found->point[0], found->point[1], found->point[2]};
    }
    if (!player) return {};
    const game::PlayerEnvironment::Position& position = player->position;
    if (key == playerFeet) return Point{position.point[0], position.feetY, position.point[2]};
    if (key == player->life) return Point{position.point[0], position.point[1], position.point[2]};
    return {};
}

Value labelRow(double x, double y, double size, uint32_t color, const std::string& text) {
    return {{"x", x}, {"y", y}, {"size", size}, {"color", color}, {"text", text}};
}

std::optional<std::array<double, 2>> projectLabel(const Point& point, const Point& anchor,
    const game::CameraSnapshot::View& camera, const std::array<int, 4>& viewport, const std::array<int, 2>& surface) {
    std::array<double, 4> clip;
    for (size_t row = 0; row < clip.size(); ++row) {
        clip[row] = camera.matrix[3 * clip.size() + row];
        for (size_t axis = 0; axis < point.size(); ++axis) {
            const double relative = point[axis] + anchor[axis] - camera.eye[axis];
            clip[row] += camera.matrix[axis * clip.size() + row] * relative;
        }
    }
    constexpr double labelNearPlane = 0.06;
    const double w = clip[3];
    if (!(w >= labelNearPlane)) return {};
    for (size_t axis = 0; axis < point.size(); ++axis) {
        if (!(clip[axis] >= -w && clip[axis] <= w)) return {};
    }
    const double x = (viewport[0] + (1 + clip[0] / w) * 0.5 * viewport[2]) / surface[0];
    const double y = 1 - (viewport[1] + (1 + clip[1] / w) * 0.5 * viewport[3]) / surface[1];
    if (!(x >= 0 && x <= 1 && y >= 0 && y <= 1)) return {};
    return std::array<double, 2>{x, y};
}
}

void Scripts::clearScreen(ScreenBatch& batch) {
    if (batch.rows.empty() && !batch.worldSpace()) return;
    if (batch.worldSpace()) --worldBatches;
    batch.rows.clear();
    batch.geometry.clear();
    batch.labels.clear();
    batch.projected.clear();
    ++screenVersion;
}

void Scripts::clearScreen(Run& run) {
    clearScreen(run.labels);
    clearScreen(run.drawing);
}

Value Scripts::updateScreen(Run& run, const std::string& name, const Value& args) {
    const bool labels = name == "$labels";
    ScreenBatch& batch = labels ? run.labels : run.drawing;
    if (args.size() == 1) {
        std::lock_guard lock(mutex);
        clearScreen(batch);
        return nullptr;
    }
    if (args.size() != 5 || !args[2].is_number())
        throw Error("script_argument", "屏幕批次参数无效");
    const int milliseconds = args[2].integer();
    if (milliseconds < minDuration || milliseconds > maxDuration)
        throw Error("script_argument", "屏幕批次时长无效");
    const std::chrono::milliseconds duration(milliseconds);
    ScreenBatch next;
    next.world = argument(args, 1);
    const Value& rows = args.at(3);
    const size_t limit = labels ? labelLimit : primitiveLimit;
    if (!rows.is_array() || rows.empty() || rows.size() > limit)
        throw Error("script_argument", "屏幕批次数量无效");
    Value overlay = Value::array();
    for (size_t index = 0; index < rows.size(); ++index) {
        const Value row = rows.at(index);
        const std::string& space = row.at("space").string();
        if (space != "screen" && space != "world") throw Error("script_argument", "绘制坐标系无效");
        const bool screen = space == "screen";
        const Value& points = row.at("points");
        const size_t axes = screen ? screenAxes : worldAxes;
        if (!points.is_array() || (labels ? points.size() != axes :
            points.size() != axes * lineVertices && points.size() != axes * triangleVertices))
            throw Error("script_argument", "绘制坐标数量无效");
        const double rawColor = row.at("color").number();
        if (rawColor < 0 || rawColor > UINT32_MAX) throw Error("script_argument", "绘制颜色无效");
        const uint32_t color = static_cast<uint32_t>(rawColor);
        if (labels) {
            const double size = row.at("size").number();
            const std::string& text = row.at("text").string();
            if (screen) overlay.push_back(labelRow(points.at(0).number(), points.at(1).number(), size, color, text));
            else next.labels.push_back({{points.at(0).number(), points.at(1).number(), points.at(2).number()}, anchorKey(row.at("anchor").string()), size, color, text});
            continue;
        }
        if (screen) {
            overlay.push_back(row);
            continue;
        }
        render::Primitive primitive;
        primitive.color = color;
        primitive.width = static_cast<float>(row.at("width").number());
        primitive.triangle = points.size() == worldAxes * triangleVertices;
        for (size_t i = 0; i < points.size(); ++i) primitive.points[i] = points[i].number();
        next.geometry.push_back(primitive);
    }
    if (!next.geometry.empty()) next.anchor = anchorKey(argument(args, 4));
    if (!overlay.empty()) next.rows = overlay.dump();
    std::lock_guard lock(mutex);
    if (run.phase != "running") throw Error("script_stopped", "脚本已停止");
    if (next.world != stringField(shared("$screenWorld", nullptr).get(), "revision"))
        throw Error("world_changed", "world_changed");
    if (Clock::now() - batch.submitted < submitInterval) throw Error("script_rate", "screen submission rate limit");
    if (!next.rows.empty()) activateScriptLabels();
    next.submitted = Clock::now();
    next.deadline = next.submitted + duration;
    const bool previousWorld = batch.worldSpace();
    const bool nextWorld = next.worldSpace();
    batch = std::move(next);
    if (previousWorld && !nextWorld) --worldBatches;
    if (!previousWorld && nextWorld) ++worldBatches;
    ++screenVersion;
    return nullptr;
}

std::vector<uint64_t> Scripts::drawingEntityKeys(uint64_t revision) {
    std::vector<uint64_t> keys;
    const std::string world = std::to_string(revision);
    const Clock::time_point now = Clock::now();
    std::lock_guard lock(mutex);
    for (const auto& [name, run] : runs) {
        const ScreenBatch& drawing = run->drawing;
        if (drawing.world == world && drawing.deadline > now && game::actorMap::isRemoteKey(drawing.anchor))
            keys.push_back(drawing.anchor);
        const ScreenBatch& labels = run->labels;
        if (labels.world != world || labels.deadline <= now) continue;
        for (const WorldLabel& label : labels.labels) {
            if (game::actorMap::isRemoteKey(label.anchor)) keys.push_back(label.anchor);
        }
    }
    std::ranges::sort(keys);
    const auto repeated = std::ranges::unique(keys);
    keys.erase(repeated.begin(), repeated.end());
    return keys;
}

void Scripts::renderWorld(uint64_t revision, const game::CameraSnapshot::View& camera,
    const std::array<int, 4>& viewport, const std::array<int, 2>& surface,
    const std::optional<game::PlayerEnvironment::Anchor>& player, std::vector<render::Primitive>& output,
    std::span<const game::PlayerEnvironment::EntityAnchor> entities) {
    output.clear();
    const std::string world = std::to_string(revision);
    const Clock::time_point now = Clock::now();
    std::lock_guard lock(mutex);
    for (const auto& [name, run] : runs) {
        ScreenBatch& drawing = run->drawing;
        if (!drawing.geometry.empty() && (drawing.world != world || drawing.deadline <= now)) clearScreen(drawing);
        const std::optional<Point> origin = anchorPosition(drawing.anchor, player, entities);
        if (origin) {
            for (render::Primitive primitive : drawing.geometry) {
                const size_t vertices = primitive.triangle ? triangleVertices : lineVertices;
                for (size_t vertex = 0; vertex < vertices; ++vertex)
                    for (size_t axis = 0; axis < worldAxes; ++axis)
                        primitive.points[vertex * worldAxes + axis] += (*origin)[axis];
                output.push_back(primitive);
            }
        }
        ScreenBatch& labels = run->labels;
        if (labels.labels.empty()) continue;
        if (labels.world != world || labels.deadline <= now) {
            clearScreen(labels);
            continue;
        }
        Value rows = Value::array();
        for (const WorldLabel& label : labels.labels) {
            const std::optional<Point> origin = anchorPosition(label.anchor, player, entities);
            if (!origin) continue;
            const std::optional<std::array<double, 2>> point = projectLabel(label.point, *origin, camera, viewport, surface);
            if (point) rows.push_back(labelRow((*point)[0], (*point)[1], label.size, label.color, label.text));
        }
        std::string projected;
        if (!rows.empty()) projected = rows.dump();
        if (projected != labels.projected) {
            if (labels.projected.empty()) activateScriptLabels();
            labels.projected = std::move(projected);
            ++screenVersion;
        }
        labels.projectedAt = now;
    }
}

void Scripts::clearProjectedLabels() {
    std::lock_guard lock(mutex);
    for (const auto& [name, run] : runs) {
        if (run->labels.projected.empty()) continue;
        run->labels.projected.clear();
        ++screenVersion;
    }
}

void Scripts::drawingFailed(const Error& error) {
    std::lock_guard lock(mutex);
    for (const auto& [name, run] : runs) {
        if (run->drawing.geometry.empty()) continue;
        run->error = error.what();
        clearScreen(run->drawing);
    }
}

Json Scripts::screen(std::string_view since) {
    const bool allowed = authorized();
    std::lock_guard lock(mutex);
    const std::string world = stringField(shared("$screenWorld", nullptr).get(), "revision");
    const Clock::time_point now = Clock::now();
    for (const auto& [name, run] : runs) {
        for (ScreenBatch* batch : {&run->labels, &run->drawing}) {
            if (!allowed || batch->world != world || batch->deadline <= now) clearScreen(*batch);
        }
        ScreenBatch& batch = run->labels;
        if (!batch.projected.empty() && now - batch.projectedAt > projectionAge) {
            batch.projected.clear();
            ++screenVersion;
        }
    }
    Json result = object();
    const std::string version = std::to_string(screenVersion);
    setString(result.get(), "version", version);
    if (since == version) return result;
    cJSON* labels = cJSON_AddArrayToObject(result.get(), "labels");
    cJSON* drawing = cJSON_AddArrayToObject(result.get(), "drawing");
    for (const auto& [name, run] : runs) {
        if (!run->labels.rows.empty()) cJSON_AddItemToArray(labels, cJSON_CreateRaw(run->labels.rows.c_str()));
        if (!run->labels.projected.empty()) cJSON_AddItemToArray(labels, cJSON_CreateRaw(run->labels.projected.c_str()));
        if (!run->drawing.rows.empty()) cJSON_AddItemToArray(drawing, cJSON_CreateRaw(run->drawing.rows.c_str()));
    }
    return result;
}

}
