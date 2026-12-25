#include "TrajectoryFeature.h"

#include "ActorComponents.h"
#include "BlockData.h"
#include "Startup.h"
#include "render/TrajectoryGeometry.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace infinite::game {
namespace {
using trajectory::Hit;
using trajectory::Medium;
using trajectory::Point;
using trajectory::Trace;
using namespace std::chrono_literals;

constexpr size_t maximumTargets = 128;
constexpr unsigned maximumRays = 96, maximumReads = 192;
constexpr std::string_view bow = "minecraft:bow", trident = "minecraft:trident";
constexpr std::chrono::microseconds scanBudget{750};
constexpr auto maxAge = 150ms, presentationDelay = 60ms;

struct Setting { const char* key; const char* label; int minimum; int maximum; };
constexpr Setting glowField{"glowPercent", "外发光强度", 0, 200};
constexpr Setting widthField{"trajectoryWidth", "路线线宽", 25, 200};
constexpr Setting markerField{"trajectoryMarkerSize", "落点环与十字大小", 25, 200};

int setting(const cJSON& request, const Setting& field) {
    const int64_t value = integerField(&request, field.key);
    if (value < field.minimum || value > field.maximum) throw Error("invalid_argument", field.label);
    return static_cast<int>(value);
}

uint32_t color(std::string_view text) {
    if (text.size() != 7 || text.front() != '#') throw Error("invalid_argument", "颜色需要 #RRGGBB 格式");
    uint32_t rgb;
    const char* end = text.data() + text.size();
    const std::from_chars_result parsed = std::from_chars(text.data() + 1, end, rgb, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != end) throw Error("invalid_argument", "颜色需要 #RRGGBB 格式");
    return rgb;
}

std::string colorHex(uint32_t rgb) {
    char text[8];
    std::snprintf(text, sizeof(text), "#%06X", rgb);
    return text;
}

Medium material(std::string_view id) {
    if (id.starts_with("minecraft:")) id.remove_prefix(std::string_view("minecraft:").size());
    if (id == "water" || id == "flowing_water" || id == "bubble_column" || id == "lava" || id == "flowing_lava")
        return Medium::Liquid;
    return Medium::Air;
}

std::string projectileName(trajectory::Kind kind) {
    using enum trajectory::Kind;
    switch (kind) {
    case Bow: return "bow";
    case Trident: return "trident";
    case Pearl: return "ender_pearl";
    case Snowball: return "snowball";
    case Egg: return "egg";
    case Potion: return "potion";
    case Experience: return "experience_bottle";
    }
    std::abort();
}

Json pointJson(const Point& point) {
    Json result = object();
    cJSON_AddNumberToObject(result.get(), "x", point[0]);
    cJSON_AddNumberToObject(result.get(), "y", point[1]);
    cJSON_AddNumberToObject(result.get(), "z", point[2]);
    return result;
}

Json unavailable(const char* reason) {
    Json result = object();
    cJSON_AddFalseToObject(result.get(), "ready");
    setString(result.get(), "reason", reason);
    return result;
}
}

void TrajectoryFeature::install(Signatures& signatures) {
    if (installed.load(std::memory_order_acquire)) return;
    bowSpawn = signatures.resolve("Trajectory_spawnPosition");
    cameraState = signatures.resolve("ClientInstance_getFreeCameraState");
    const uintptr_t table = signatures.resolve("ClientInstance_fishingAddressPoint");
    if (signatures.image().pointer(table + abi::ClientInstance_freeCameraStateVirtualSlot * sizeof(uintptr_t)) != cameraState)
        throw Error("game_signature", "抛物线自由视角入口已变化");
    installed.store(true, std::memory_order_release);
}

bool TrajectoryFeature::ready(const Startup& startup) {
    const PlayerEnvironment& environment = startup.playerEnvironment;
    return startup.trajectory.installed.load(std::memory_order_acquire) && startup.worlds.ready() && startup.clients.ready() &&
        startup.camera.ready() && startup.inventoryReader.ready() && environment.ready(PlayerEnvironment::Kind::Ray) &&
        environment.ready(PlayerEnvironment::Kind::Spatial) && environment.ready(PlayerEnvironment::Kind::Health) &&
        startup.playerObservation.ready(PlayerObservation::Kind::View) && startup.playerObservation.ready(PlayerObservation::Kind::ItemUse);
}

void TrajectoryFeature::tick(Startup& startup, void* game) {
    if (!enabled.load(std::memory_order_acquire)) return;
    std::lock_guard lock(mutex);
    if (!enabled.load(std::memory_order_relaxed)) return;
    const auto clear = [&] { previous.reset(); samples = {}; };
    if (!startup.visibleWorld || !startup.authentication.authorized()) {
        clear();
        return;
    }
    void* client = startup.clients.primary(game);
    void* player = startup.clients.player(client);
    if (!player || !PlayerEnvironment::virtualIs(client, abi::ClientInstance_freeCameraStateVirtualSlot, cameraState)) {
        clear();
        return;
    }
    const void* state = reinterpret_cast<const void*(*)(void*)>(cameraState)(client);
    if (field<uint32_t>(state, abi::ClientInstance_freeCameraModeOffset) != 0) {
        clear();
        return;
    }
    try {
        sample(startup, player, client, startup.worlds.revision(), Clock::now());
    } catch (const Error& error) {
        if (error.code != "inventory_unavailable" && error.code != "inventory_wire" && error.code != "player_position_unavailable") throw;
        clear();
    }
}

void TrajectoryFeature::sample(Startup& startup, void* player, void* client, uint64_t world, Clock::time_point now) {
    PlayerEnvironment& environment = startup.playerEnvironment;
    const std::optional<InventoryReader::SelectedStack> item = startup.inventoryReader.selectedStack(player, trajectory::supports);
    if (!item || !item->maximumUseTicks) {
        previous.reset();
        samples = {};
        return;
    }
    const std::optional<trajectory::Kind> kind = trajectory::projectileKind(item->identifier);
    assert(kind);
    int maximumUseTicks = *item->maximumUseTicks;
    const PlayerEnvironment::Position playerPosition = environment.playerPosition(player);
    const Point position{playerPosition.point[0], playerPosition.point[1], playerPosition.point[2]};
    const uint32_t actor = field<uint32_t>(player, abi::Actor_entityOffset);
    Point movement{};
    if (previous && previous->world == world && previous->actor == actor && now - previous->time <= 100ms) {
        const Point delta = trajectory::difference(position, previous->point);
        const double ticks = std::chrono::duration<double, std::milli>(now - previous->time).count() / 50.;
        if (trajectory::length(delta) < 2 && ticks > 0) movement = trajectory::scale(delta, 1 / std::max(ticks, 1.));
        if (hasActorComponent(player, abi::PlayerEnvironment_groundHash)) movement[1] = 0;
    }
    previous = Position{world, actor, position, now};
    const Json angles = startup.playerObservation.sample(PlayerObservation::Kind::View, player, client);
    const cJSON* pitch = cJSON_GetObjectItemCaseSensitive(angles.get(), "pitch");
    const cJSON* yaw = cJSON_GetObjectItemCaseSensitive(angles.get(), "yaw");
    std::optional<int> useTicks;
    if (item->identifier == bow || item->identifier == trident) {
        const Json use = startup.playerObservation.sample(PlayerObservation::Kind::ItemUse, player, client);
        if (stringField(use.get(), "state") == "using") {
            const cJSON* id = cJSON_GetObjectItemCaseSensitive(use.get(), "itemId");
            const cJSON* elapsed = cJSON_GetObjectItemCaseSensitive(use.get(), "elapsedTicks");
            if (!cJSON_IsString(id) || item->identifier != id->valuestring || !cJSON_IsNumber(elapsed)) {
                samples = {};
                return;
            }
            useTicks = elapsed->valueint;
            maximumUseTicks = static_cast<int>(integerField(use.get(), "maximumTicks"));
        }
    }
    Point bowOrigin{};
    if (item->identifier == bow) {
        const PlayerEnvironment::Vec3 spawn = reinterpret_cast<PlayerEnvironment::Vec3(*)(const void*, float)>(bowSpawn)(player, 1.f);
        bowOrigin = {spawn.x, spawn.y, spawn.z};
    }
    const std::optional<trajectory::Flight> flight = trajectory::launch(item->identifier, position, bowOrigin, movement,
        pitch->valuedouble, yaw->valuedouble, useTicks);
    trajectory::Path path;
    if (flight) path = predict(environment, player, client, *flight, now);
    if (world != startup.worlds.revision()) {
        samples = {};
        return;
    }
    const Sample current{world, actor, item->slot, item->stackId, maximumUseTicks, useTicks, flight, *kind, path, now};
    if (samples.back()) {
        const Sample& last = *samples.back();
        if (last.world != world || last.actor != actor || last.slot != current.slot || last.stack != current.stack ||
            last.useTicks.has_value() != current.useTicks.has_value() || last.kind != current.kind ||
            last.path.hit.type != path.hit.type || last.path.hit.entity != path.hit.entity ||
            last.path.hit.face != path.hit.face || (last.path.size >= 2) != (path.size >= 2)) samples = {};
    }
    std::shift_left(samples.begin(), samples.end(), 1);
    samples.back() = current;
}

trajectory::Path TrajectoryFeature::predict(PlayerEnvironment& environment, void* player, void* client,
    const trajectory::Flight& flight, Clock::time_point now) {
    void* dimension = reinterpret_cast<void*(*)(void*)>(environment.dimension)(player);
    if (!dimension) return {};
    const PlayerEnvironment::BlockSource source = environment.openBlocks(client, dimension);
    if (source.error || field<uintptr_t>(source.source, 0) != environment.sourceTable) return {};

    std::vector<trajectory::Target> targets;
    environment.visitRemoteActors(player, dimension, [&](void* target) {
        if (targets.size() == maximumTargets || Clock::now() - now >= scanBudget) return false;
        const PlayerEnvironment::ActorFacts facts = environment.actorFacts(target);
        if (facts.health == 0 && facts.maxHealth > 0) return true;
        const std::optional<PlayerEnvironment::Location> found = environment.actorLocation(target);
        if (!found) return true;
        const PlayerEnvironment::Shape& box = found->shape;
        targets.push_back({actorMap::remoteKey(target), {box.lower.x, box.lower.y, box.lower.z},
            {box.upper.x, box.upper.y, box.upper.z}});
        return true;
    });

    struct Cell { int x, y, z; Medium medium; };
    std::array<Cell, 32> cache{};
    size_t cached = 0, next = 0;
    unsigned rays = 0, reads = 0;
    const Clock::time_point started = Clock::now();
    const auto budget = [&] { return rays < maximumRays && reads < maximumReads && Clock::now() - started < scanBudget; };
    const auto cell = [&](int x, int y, int z) {
        for (size_t index = 0; index < cached; ++index) {
            const Cell& known = cache[index];
            if (known.x == x && known.y == y && known.z == z) return known.medium;
        }
        if (!budget()) return Medium::Unknown;
        ++reads;
        const PlayerEnvironment::BlockView view = environment.readBlock(source, {x, y, z});
        if (view.error) return Medium::Unknown;
        const void* legacy = field<const void*>(view.block, abi::PlayerEnvironment_blockLegacy);
        const Medium medium = material(blockName(legacy));
        cache[next] = {x, y, z, medium};
        next = (next + 1) % cache.size();
        cached = std::min(cached + 1, cache.size());
        return medium;
    };
    const auto medium = [&](const Point& point) {
        return cell(static_cast<int>(std::floor(point[0])), static_cast<int>(std::floor(point[1])), static_cast<int>(std::floor(point[2])));
    };
    const auto trace = [&](const Point& from, const Point& to) -> Hit {
        if (!budget() || !trajectory::walkCells(from, to, [&](int x, int y, int z) { return cell(x, y, z) != Medium::Unknown; })) return {};
        ++rays;
        const PlayerEnvironment::Vec3 start{float(from[0]), float(from[1]), float(from[2])};
        const PlayerEnvironment::Vec3 end{float(to[0]), float(to[1]), float(to[2])};
        const std::optional<PlayerEnvironment::RayResult> ray = environment.clipBlocks(source, start, end);
        if (!ray) return {};
        Hit block{Trace::Clear};
        if (ray->block) {
            const PlayerEnvironment::RayIntersection& hit = *ray->block;
            block = {Trace::Block, {hit.point.x, hit.point.y, hit.point.z}, hit.face};
        }
        return trajectory::nearestHit(from, to, block, targets);
    };
    return trajectory::predict(flight, medium, trace);
}

void TrajectoryFeature::draw(Startup& startup, const FeatureRender& frame) {
    const Clock::time_point now = Clock::now();
    const Clock::time_point display = now - presentationDelay;
    std::optional<Sample> before, after;
    Style presentation;
    {
        std::lock_guard lock(mutex);
        if (!enabled.load(std::memory_order_relaxed) || !samples.back() ||
            samples.back()->world != frame.world || now - samples.back()->time > maxAge || samples.back()->path.size < 2) return;
        for (const std::optional<Sample>& sample : samples) {
            if (!sample) continue;
            if (sample->time <= display) before = sample;
            if (sample->time > display && !after) after = sample;
        }
        if (!after) after = samples.back();
        presentation = style;
    }
    trajectory::Path path = after->path;
    if (before && after->time > before->time && after->time - before->time <= 100ms && before->world == after->world &&
        before->actor == after->actor && before->kind == after->kind && before->slot == after->slot &&
        before->stack == after->stack && before->useTicks.has_value() == after->useTicks.has_value()) {
        const double numerator = std::chrono::duration<double>(display - before->time).count();
        const double denominator = std::chrono::duration<double>(after->time - before->time).count();
        const std::optional<trajectory::Path> interpolated = trajectory::interpolate(before->path, after->path, numerator / denominator);
        if (interpolated) path = *interpolated;
    }
    startup.geometry.clear();
    render::trajectoryGeometry(path, presentation.color, presentation.glow, presentation.width, presentation.marker, startup.geometry);
    startup.worldBatch.drawGlowGeometry(frame.view, startup.geometry, frame.viewport, true,
        static_cast<float>(presentation.glow) / 100.0f);
}

void TrajectoryFeature::reset(FeatureReset reason) {
    std::lock_guard lock(mutex);
    if (reason == FeatureReset::Session) enabled.store(false, std::memory_order_release);
    previous.reset();
    samples = {};
}

void TrajectoryFeature::toggle(Startup& startup) {
    std::lock_guard lock(mutex);
    const bool next = !enabled.load(std::memory_order_relaxed);
    if (next && !ready(startup)) throw Error("trajectory_unavailable", "抛物线观察入口不可用");
    previous.reset();
    samples = {};
    enabled.store(next, std::memory_order_release);
}

void TrajectoryFeature::configure(const cJSON& request) {
    const Style updated{color(stringField(&request, "colorHex")), setting(request, glowField),
        setting(request, widthField), setting(request, markerField)};
    std::lock_guard lock(mutex);
    style = updated;
}

Json TrajectoryFeature::status(bool available) const {
    std::lock_guard lock(mutex);
    Json result = object();
    setString(result.get(), "colorHex", colorHex(style.color));
    cJSON_AddBoolToObject(result.get(), "ready", available);
    cJSON_AddBoolToObject(result.get(), "enabled", enabled.load(std::memory_order_relaxed));
    cJSON_AddNumberToObject(result.get(), glowField.key, style.glow);
    cJSON_AddNumberToObject(result.get(), widthField.key, style.width);
    cJSON_AddNumberToObject(result.get(), markerField.key, style.marker);
    return result;
}

Json TrajectoryFeature::scriptSample(const Startup& startup, bool launchState) const {
    std::lock_guard lock(mutex);
    const uint64_t world = startup.worldRevision();
    if (!world) return unavailable("world_unavailable");
    if (!enabled.load(std::memory_order_relaxed)) return unavailable("trajectory_disabled");
    const std::optional<Sample>& latest = samples.back();
    const Clock::time_point now = Clock::now();
    if (!latest || latest->world != world || now - latest->time > maxAge || (!launchState && latest->path.size < 2))
        return unavailable(launchState ? "launch_state_pending" : "trajectory_pending");
    const Sample& sample = *latest;
    Json result = object();
    const std::string revision = std::to_string(world);
    cJSON_AddTrueToObject(result.get(), "ready");
    setString(result.get(), "worldRevision", revision);
    cJSON_AddNumberToObject(result.get(), "ageMs", std::chrono::duration_cast<std::chrono::milliseconds>(now - sample.time).count());
    setString(result.get(), "kind", projectileName(sample.kind));
    cJSON_AddBoolToObject(result.get(), "charging", sample.useTicks.has_value());
    if (launchState) writeLaunch(*result, sample);
    else writePath(*result, sample, revision);
    if (startup.worldRevision() != world || Clock::now() - sample.time > maxAge)
        return unavailable(launchState ? "launch_state_expired" : "trajectory_expired");
    return result;
}

void TrajectoryFeature::writeLaunch(cJSON& result, const Sample& sample) {
    cJSON_AddNumberToObject(&result, "slot", sample.slot);
    cJSON_AddNumberToObject(&result, "maximumUseTicks", sample.maximumUseTicks);
    if (sample.useTicks) {
        cJSON_AddNumberToObject(&result, "elapsedUseTicks", *sample.useTicks);
        cJSON_AddNumberToObject(&result, "remainingUseTicks", sample.maximumUseTicks - *sample.useTicks);
    } else {
        cJSON_AddNullToObject(&result, "elapsedUseTicks");
        cJSON_AddNullToObject(&result, "remainingUseTicks");
    }
    if (!sample.flight) {
        cJSON_AddNullToObject(&result, "motion");
        return;
    }
    const trajectory::Flight& flight = *sample.flight;
    cJSON* motion = cJSON_AddObjectToObject(&result, "motion");
    cJSON_AddItemToObject(motion, "origin", pointJson(flight.origin).release());
    cJSON_AddItemToObject(motion, "velocity", pointJson(flight.velocity).release());
    cJSON_AddNumberToObject(motion, "baseSpeed", flight.baseSpeed);
}

void TrajectoryFeature::writePath(cJSON& result, const Sample& sample, const std::string& revision) {
    cJSON_AddNumberToObject(&result, "flightTicks", sample.path.duration);
    cJSON* points = cJSON_AddArrayToObject(&result, "points");
    for (size_t index = 0; index < sample.path.size; ++index)
        cJSON_AddItemToArray(points, pointJson(sample.path.points[index]).release());
    const Hit& hit = sample.path.hit;
    if (hit.type != Trace::Block && hit.type != Trace::Entity) {
        cJSON_AddNullToObject(&result, "impact");
        return;
    }
    Json impact = pointJson(hit.point);
    if (hit.type == Trace::Block) {
        setString(impact.get(), "kind", "block");
        cJSON_AddNumberToObject(impact.get(), "face", hit.face);
    } else {
        setString(impact.get(), "kind", "entity");
        cJSON* entity = cJSON_AddObjectToObject(impact.get(), "entity");
        setString(entity, "key", std::to_string(hit.entity));
        setString(entity, "worldRevision", revision);
    }
    cJSON_AddItemToObject(&result, "impact", impact.release());
}

Json TrajectoryFeature::schema() {
    Json result(cJSON_CreateArray(), cJSON_Delete);
    Json color = object();
    setString(color.get(), "key", "colorHex");
    setString(color.get(), "label", "路线与落点颜色（#RRGGBB）");
    setString(color.get(), "type", "color");
    setString(color.get(), "default", colorHex(Style::defaultColor));
    cJSON_AddItemToArray(result.get(), color.release());
    for (const Setting& field : {glowField, widthField, markerField}) {
        Json row = object();
        setString(row.get(), "key", field.key);
        setString(row.get(), "label", field.label);
        setString(row.get(), "type", "integer");
        setString(row.get(), "unit", "%");
        cJSON_AddNumberToObject(row.get(), "min", field.minimum);
        cJSON_AddNumberToObject(row.get(), "max", field.maximum);
        cJSON_AddNumberToObject(row.get(), "default", Style::defaultScale);
        cJSON_AddItemToArray(result.get(), row.release());
    }
    return result;
}

Feature TrajectoryFeature::descriptor() {
    Feature feature{"trajectoryPreview", "抛物线显示", "观察",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) { return call.game.trajectory.status(ready(call.game)); }},
         {"snapshot", ControlAccess::Script, [](const FeatureCall& call) { return call.game.trajectory.scriptSample(call.game, false); }, false, true},
         {"launchState", ControlAccess::Script, [](const FeatureCall& call) { return call.game.trajectory.scriptSample(call.game, true); }, false, true}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
            call.game.trajectory.toggle(call.game);
            return call.game.trajectory.status(ready(call.game));
        }}, {"configure", ControlAccess::Authorized, [](const FeatureCall& call) {
            call.game.trajectory.configure(*call.args);
            return call.game.trajectory.status(ready(call.game));
        }}}};
    feature.settings = schema;
    feature.reset = [](Startup& startup, FeatureReset reason) { startup.trajectory.reset(reason); };
    feature.tick = [](Startup& startup, void* game) { startup.trajectory.tick(startup, game); };
    feature.renders = [](const Startup& startup) { return startup.trajectory.enabled.load(std::memory_order_acquire); };
    feature.render = [](Startup& startup, const FeatureRender& frame) { startup.trajectory.draw(startup, frame); };
    feature.scriptToggle = "toggleTrajectoryPreview";
    return feature;
}
}
