#include "DeathDissolve.h"
#include "StyleFields.h"

#include <algorithm>
#include <cassert>

namespace infinite {
namespace {

constexpr std::chrono::milliseconds totalLifetime{1850};
constexpr std::chrono::milliseconds actorCacheTtl{2500};
constexpr std::chrono::milliseconds pendingDeathTtl{1000};
constexpr std::chrono::milliseconds dedupeWindow{1850};

// Parse ActorEventPacket prefix: VarUInt64 runtimeId + uint8_t eventId.
bool parseActorDeathEvent(std::string_view body, uint64_t& runtimeId) {
    uint64_t value = 0;
    unsigned shift = 0;
    size_t offset = 0;
    while (offset < body.size()) {
        const unsigned char byte = static_cast<unsigned char>(body[offset++]);
        if (shift == 63 && byte > 1) return false;
        value |= static_cast<uint64_t>(byte & 0x7fU) << shift;
        if ((byte & 0x80U) == 0) {
            if (offset >= body.size()) return false;
            const uint8_t eventId = static_cast<uint8_t>(body[offset]);
            if (eventId != DeathDissolve::deathAnimationEvent || value == 0) return false;
            runtimeId = value;
            return true;
        }
        shift += 7;
        if (shift >= 64) return false;
    }
    return false;
}

} // namespace

Json DeathDissolve::schema() {
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    style::addIntegerField(*fields, "glowPercent", "发光强度", style::minGlowPercent,
        style::maxGlowPercent, style::defaultGlowPercent, "%");
    style::addColorField(*fields, "color", "粒子颜色", style::defaultRgb);
    return fields;
}

Json DeathDissolve::statusLocked(bool ready) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", active);
    cJSON_AddNumberToObject(result.get(), "bursts", bursts.size());
    cJSON_AddNumberToObject(result.get(), "glowPercent", glowPercent);
    setString(result.get(), "color", style::formatHexRgb(rgb));
    setString(result.get(), "reason", error);
    return result;
}

Json DeathDissolve::status(bool ready) const {
    std::lock_guard lock(mutex);
    return statusLocked(ready);
}

Json DeathDissolve::toggle(bool ready) {
    std::lock_guard lock(mutex);
    active = !active;
    error.clear();
    if (!active) clearLocked();
    return statusLocked(ready);
}

Json DeathDissolve::setEnabled(bool ready, bool enabled) {
    std::lock_guard lock(mutex);
    active = enabled;
    error.clear();
    if (!active) clearLocked();
    return statusLocked(ready);
}

Json DeathDissolve::configure(bool ready, const cJSON& request) {
    std::lock_guard lock(mutex);
    style::applyPatch(request, rgb, glowPercent);
    return statusLocked(ready);
}

bool DeathDissolve::enabled() const {
    std::lock_guard lock(mutex);
    return active;
}

float DeathDissolve::glowScale() const {
    std::lock_guard lock(mutex);
    return static_cast<float>(glowPercent) / 100.0f;
}

void DeathDissolve::reset(bool session) {
    std::lock_guard lock(mutex);
    if (session) active = false;
    error.clear();
    clearLocked();
}

void DeathDissolve::leave() {
    std::lock_guard lock(mutex);
    clearLocked();
}

bool DeathDissolve::shouldSuppress(void* actor, uint64_t runtimeId, Clock::time_point now) const {
    std::lock_guard lock(mutex);
    if (!active) return false;
    if (runtimeId != 0) {
        const auto found = recentDeaths.find(runtimeId);
        if (found != recentDeaths.end() && now - found->second < dedupeWindow) return true;
    }
    if (actor != nullptr) {
        const auto found = suppressedActors.find(actor);
        if (found != suppressedActors.end() && now - found->second < dedupeWindow) return true;
    }
    return false;
}

void DeathDissolve::cacheFrameModels(uint64_t world, std::span<const FrameActorModel> models,
    const std::array<float, 3>& eye, const std::array<float, 16>& viewProj, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!active) return;
    if (revision != 0 && revision != world) clearLocked();
    revision = world;
    ++historyFrameId;

    for (const FrameActorModel& src : models) {
        if (src.runtimeId == 0 || (src.triangles.empty() && src.cubes.empty())) continue;
        const auto dead = recentDeaths.find(src.runtimeId);
        if (dead != recentDeaths.end() && now - dead->second < dedupeWindow) continue;
        CachedModel& dst = cachedModels[src.runtimeId];
        dst.actor = src.actor;
        dst.frameId = historyFrameId;
        dst.captureEye = eye;
        dst.captureMatrix = viewProj;
        dst.seen = now;
        dst.triangles.clear();
        dst.triangles.reserve(src.triangles.size());
        for (const render::ModelTriangle& tri : src.triangles) {
            dst.triangles.push_back({
                {tri.a[0] + eye[0], tri.a[1] + eye[1], tri.a[2] + eye[2]},
                {tri.b[0] + eye[0], tri.b[1] + eye[1], tri.b[2] + eye[2]},
                {tri.c[0] + eye[0], tri.c[1] + eye[1], tri.c[2] + eye[2]},
                tri.entityId
            });
        }
        dst.cubes.clear();
        dst.cubes.reserve(src.cubes.size());
        for (const render::ModelCube& cube : src.cubes) {
            dst.cubes.push_back({
                {cube.origin[0] + eye[0], cube.origin[1] + eye[1], cube.origin[2] + eye[2]},
                cube.axisU, cube.axisV, cube.axisW
            });
        }
        const auto pending = pendingDeaths.find(src.runtimeId);
        if (pending != pendingDeaths.end()) {
            spawnFromModelLocked(world, src.runtimeId, src.runtimeId, dst, now);
            recentDeaths[src.runtimeId] = now;
            if (dst.actor) suppressedActors[dst.actor] = now;
            pendingDeaths.erase(pending);
        }
    }
    std::erase_if(cachedModels, [now](const auto& item) { return now - item.second.seen > actorCacheTtl; });
    std::erase_if(suppressedActors, [now](const auto& item) { return now - item.second >= dedupeWindow; });
}

std::vector<DeathDissolve::AtlasCapture> DeathDissolve::drainAtlasCaptures() {
    std::lock_guard lock(mutex);
    std::vector<AtlasCapture> out;
    out.swap(pendingCaptures);
    return out;
}

void DeathDissolve::spawnFallbackLocked(uint64_t world, uint64_t seedKey, uint64_t runtimeId,
    const std::array<double, 3>& feet, double width, double height, Clock::time_point now) {
    CachedModel fallback{};
    const float w = static_cast<float>(std::max(0.35, width));
    const float h = static_cast<float>(std::max(0.45, height));
    const float x0 = static_cast<float>(feet[0]) - w * 0.5f;
    const float y0 = static_cast<float>(feet[1]);
    const float z0 = static_cast<float>(feet[2]) - w * 0.5f;
    fallback.cubes.push_back({{x0, y0, z0}, {w, 0.0f, 0.0f}, {0.0f, h, 0.0f}, {0.0f, 0.0f, w}});
    spawnFromModelLocked(world, seedKey, runtimeId, fallback, now);
}

void DeathDissolve::recordFreshDeathLocked(uint64_t world, uint64_t seedKey, uint64_t runtimeId,
    const std::array<double, 3>& feet, double width, double height, Clock::time_point now) {
    if (runtimeId != 0) {
        const auto recent = recentDeaths.find(runtimeId);
        if (recent != recentDeaths.end() && now - recent->second < dedupeWindow) return;
        recentDeaths[runtimeId] = now;
        const auto model = cachedModels.find(runtimeId);
        if (model != cachedModels.end() && now - model->second.seen <= actorCacheTtl) {
            if (model->second.actor) suppressedActors[model->second.actor] = now;
            spawnFromModelLocked(world, seedKey, runtimeId, model->second, now);
            return;
        }
    }
    spawnFallbackLocked(world, seedKey, runtimeId, feet, width, height, now);
}

void DeathDissolve::receiveActorEvent(uint64_t world, std::string_view body, Clock::time_point now) {
    uint64_t runtimeId = 0;
    if (!parseActorDeathEvent(body, runtimeId)) return;
    std::lock_guard lock(mutex);
    if (!active) return;
    if (revision != 0 && revision != world) clearLocked();
    revision = world;
    const auto recent = recentDeaths.find(runtimeId);
    if (recent != recentDeaths.end() && now - recent->second < dedupeWindow) return;
    const auto model = cachedModels.find(runtimeId);
    if (model != cachedModels.end() && now - model->second.seen <= actorCacheTtl) {
        recentDeaths[runtimeId] = now;
        if (model->second.actor) suppressedActors[model->second.actor] = now;
        spawnFromModelLocked(world, runtimeId, runtimeId, model->second, now);
        pendingDeaths.erase(runtimeId);
        return;
    }
    const auto cached = cachedActors.find(runtimeId);
    if (cached != cachedActors.end() && now - cached->second.seen <= actorCacheTtl) {
        recentDeaths[runtimeId] = now;
        spawnFallbackLocked(world, runtimeId, runtimeId, cached->second.feet,
            cached->second.width, cached->second.height, now);
        pendingDeaths.erase(runtimeId);
        return;
    }
    pendingDeaths[runtimeId] = now;
}

void DeathDissolve::observe(uint64_t world, std::span<const ActorSample> actors, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!active) return;
    if (revision != world) {
        clearLocked();
        revision = world;
    }
    std::erase_if(bursts, [now](const Burst& burst) { return now - burst.born >= totalLifetime; });
    std::erase_if(cachedActors, [now](const auto& item) { return now - item.second.seen > actorCacheTtl; });
    std::erase_if(pendingDeaths, [now](const auto& item) { return now - item.second > pendingDeathTtl; });
    std::erase_if(recentDeaths, [now](const auto& item) { return now - item.second >= dedupeWindow; });

    std::unordered_map<uint64_t, int32_t> next;
    next.reserve(actors.size());
    for (const ActorSample& actor : actors) {
        assert(actor.maximumHealth > 0 && actor.health >= 0 && actor.health <= actor.maximumHealth);
        if (actor.runtimeId != 0) {
            cachedActors[actor.runtimeId] = {actor.position, actor.width, actor.height, now};
            const auto pending = pendingDeaths.find(actor.runtimeId);
            if (pending != pendingDeaths.end()) {
                recordFreshDeathLocked(world, actor.runtimeId, actor.runtimeId,
                    actor.position, actor.width, actor.height, now);
                pendingDeaths.erase(pending);
            }
        }
        const auto previous = health.find(actor.key);
        if (previous != health.end() && previous->second > 0 && actor.health == 0) {
            recordFreshDeathLocked(world, actor.key, actor.runtimeId,
                actor.position, actor.width, actor.height, now);
        }
        [[maybe_unused]] const bool inserted = next.emplace(actor.key, actor.health).second;
        assert(inserted);
    }
    health.swap(next);
}

void DeathDissolve::failed(const Error& failure) {
    std::lock_guard lock(mutex);
    active = false;
    error = failure.what();
    clearLocked();
}

void DeathDissolve::clearLocked() {
    revision = 0;
    historyFrameId = 0;
    health.clear();
    cachedActors.clear();
    cachedModels.clear();
    pendingDeaths.clear();
    recentDeaths.clear();
    suppressedActors.clear();
    pendingCaptures.clear();
    bursts.clear();
}

}
