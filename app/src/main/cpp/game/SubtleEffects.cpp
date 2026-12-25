#include "SubtleEffects.h"
#include "Startup.h"
#include <cassert>
#include <cmath>

namespace infinite::game {
namespace {
constexpr std::chrono::milliseconds spawnInterval{70};
constexpr std::chrono::milliseconds impactLifetime{420};
constexpr size_t maximumParticles = 512;
constexpr uint32_t ambientColor = 0x008bc8ff;
constexpr uint32_t statusColor = 0x00c96bffff;
constexpr uint32_t sparkColor = 0x00ff8a3d;
constexpr uint32_t dustColor = 0x00c8a878;
constexpr uint32_t airflowColor = 0x00c7f2ff;
constexpr uint32_t heatColor = 0x00ffd48a;
constexpr double heatThreshold = 1.0;
constexpr std::chrono::milliseconds dustInterval{90}, airflowInterval{55}, heatInterval{130};
constexpr std::chrono::milliseconds dustLifetime{650}, airflowLifetime{340}, heatLifetime{700};
constexpr uint32_t maximumAlpha = 255;
constexpr unsigned alphaShift = 24;

double randomUnit(uint32_t& seed) {
    seed = seed * 1664525U + 1013904223U;
    return static_cast<double>(seed >> 8) / static_cast<double>(1U << 24);
}

void drawParticle(const std::array<double, 3>& center, const std::array<double, 3>& right,
    const std::array<double, 3>& up, float size, uint32_t color, std::vector<render::Primitive>& output) {
    const std::array<double, 3> left{
        center[0] - right[0] * size, center[1] - right[1] * size, center[2] - right[2] * size};
    const std::array<double, 3> top{
        center[0] + up[0] * size, center[1] + up[1] * size, center[2] + up[2] * size};
    const std::array<double, 3> bottom{
        center[0] - up[0] * size, center[1] - up[1] * size, center[2] - up[2] * size};
    const std::array<double, 3> rightPoint{
        center[0] + right[0] * size, center[1] + right[1] * size, center[2] + right[2] * size};
    output.push_back({{center[0], center[1], center[2], left[0], left[1], left[2], top[0], top[1], top[2]},
        color, 1.0f, true});
    output.push_back({{center[0], center[1], center[2], top[0], top[1], top[2], rightPoint[0], rightPoint[1], rightPoint[2]},
        color, 1.0f, true});
    output.push_back({{center[0], center[1], center[2], rightPoint[0], rightPoint[1], rightPoint[2], bottom[0], bottom[1], bottom[2]},
        color, 1.0f, true});
    output.push_back({{center[0], center[1], center[2], bottom[0], bottom[1], bottom[2], left[0], left[1], left[2]},
        color, 1.0f, true});
}
}

int SubtleEffects::setting(const cJSON& request, const char* key, int minimum, int maximum) {
    const int64_t value = integerField(&request, key);
    if (value < minimum || value > maximum)
        throw Error("invalid_argument", std::string(key) + " 超出允许范围");
    return static_cast<int>(value);
}

Json SubtleEffects::schema() {
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    const auto add = [&](const char* key, const char* label, int minimum, int maximum, int initial) {
        cJSON* field = cJSON_CreateObject();
        cJSON_AddItemToArray(fields.get(), field);
        setString(field, "key", key);
        setString(field, "label", label);
        setString(field, "type", "integer");
        cJSON_AddNumberToObject(field, "min", minimum);
        cJSON_AddNumberToObject(field, "max", maximum);
        cJSON_AddNumberToObject(field, "default", initial);
    };
    add("density", "密度", 1, 8, 3);
    add("sizePercent", "大小", 50, 200, 100);
    add("lifetimeMs", "寿命", 300, 2000, 900);
    return fields;
}

Json SubtleEffects::statusLocked(bool ready) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", active);
    cJSON_AddNumberToObject(result.get(), "density", settings.density);
    cJSON_AddNumberToObject(result.get(), "sizePercent", settings.sizePercent);
    cJSON_AddNumberToObject(result.get(), "lifetimeMs", settings.lifetimeMs);
    cJSON_AddNumberToObject(result.get(), "particles", particles.size());
    setString(result.get(), "reason", error);
    return result;
}

Json SubtleEffects::status(bool ready) const {
    std::lock_guard lock(mutex);
    return statusLocked(ready);
}

Json SubtleEffects::toggle(bool ready) {
    std::lock_guard lock(mutex);
    active = !active;
    error.clear();
    if (!active) clearLocked();
    return statusLocked(ready);
}

Json SubtleEffects::setEnabled(bool ready, bool enabled) {
    std::lock_guard lock(mutex);
    active = enabled;
    error.clear();
    if (!active) clearLocked();
    return statusLocked(ready);
}

Json SubtleEffects::configure(const cJSON& request) {
    const Settings next{
        setting(request, "density", 1, 8),
        setting(request, "sizePercent", 50, 200),
        setting(request, "lifetimeMs", 300, 2000)};
    std::lock_guard lock(mutex);
    settings = next;
    clearLocked();
    return statusLocked(true);
}

bool SubtleEffects::enabled() const {
    std::lock_guard lock(mutex);
    return active;
}

void SubtleEffects::reset(bool session) {
    std::lock_guard lock(mutex);
    if (session) active = false;
    error.clear();
    clearLocked();
}

void SubtleEffects::leave() {
    std::lock_guard lock(mutex);
    clearLocked();
}

void SubtleEffects::observe(uint64_t world, const void* currentPlayer, std::array<double, 3> position,
    Locomotion locomotion, std::optional<float> temperature,
    const cJSON& effects, Clock::time_point now) {
    assert(currentPlayer);
    std::lock_guard lock(mutex);
    if (!active) return;
    if (revision != world || player != currentPlayer) {
        clearLocked();
        revision = world;
        player = currentPlayer;
    }
    std::erase_if(particles, [now](const Particle& particle) {
        return now - particle.born >= particle.lifetime;
    });
    if (sampled) {
        const std::array<double, 3> delta{
            position[0] - previousPosition[0], position[1] - previousPosition[1], position[2] - previousPosition[2]};
        const double horizontal = std::hypot(delta[0], delta[2]);
        const double distance = std::hypot(horizontal, delta[1]);
        const double directionX = horizontal > 0.001 ? delta[0] / horizontal : 0.0;
        const double directionZ = horizontal > 0.001 ? delta[2] / horizontal : 1.0;
        const double flightX = distance > 0.001 ? delta[0] / distance : 0.0;
        const double flightY = distance > 0.001 ? delta[1] / distance : 0.0;
        const double flightZ = distance > 0.001 ? delta[2] / distance : 1.0;
        if (locomotion.onGround && locomotion.sprinting && horizontal > 0.04 && now - lastDust >= dustInterval) {
            const int count = std::max(1, settings.density / 2);
            const int lifetimeMs = std::min(settings.lifetimeMs, static_cast<int>(dustLifetime.count()));
            for (int index = 0; index < count; ++index) {
                const double lateral = (randomUnit(seed) - 0.5) * 0.32;
                std::array<double, 3> point{
                    position[0] - directionX * 0.25 - directionZ * lateral,
                    position[1] + 0.03 + randomUnit(seed) * 0.1,
                    position[2] - directionZ * 0.25 + directionX * lateral};
                std::array<double, 3> velocity{
                    -directionX * (0.35 + randomUnit(seed) * 0.45) - directionZ * lateral,
                    0.12 + randomUnit(seed) * 0.28,
                    -directionZ * (0.35 + randomUnit(seed) * 0.45) + directionX * lateral};
                appendParticleLocked({point, now, std::chrono::milliseconds(lifetimeMs), velocity,
                    0.03f * settings.sizePercent / 100.0f, dustColor});
            }
            lastDust = now;
        }
        if (locomotion.gliding && distance > 0.02 && now - lastAirflow >= airflowInterval) {
            const int count = std::max(1, settings.density);
            const int lifetimeMs = std::min(settings.lifetimeMs, static_cast<int>(airflowLifetime.count()));
            for (int index = 0; index < count; ++index) {
                const double lateral = (randomUnit(seed) - 0.5) * 0.7;
                const double sideX = std::abs(flightZ) > 0.001 ? -flightZ : 1.0;
                const double sideZ = std::abs(flightZ) > 0.001 ? flightX : 0.0;
                std::array<double, 3> point{
                    position[0] - flightX * 0.42 + sideX * lateral,
                    position[1] + 0.55 + randomUnit(seed) * 0.75 - flightY * 0.3,
                    position[2] - flightZ * 0.42 + sideZ * lateral};
                std::array<double, 3> velocity{
                    -flightX * (2.2 + randomUnit(seed) * 1.2) + sideX * lateral * 0.8,
                    -flightY * 0.8 + (randomUnit(seed) - 0.5) * 0.35,
                    -flightZ * (2.2 + randomUnit(seed) * 1.2) + sideZ * lateral * 0.8};
                appendParticleLocked({point, now, std::chrono::milliseconds(lifetimeMs), velocity,
                    0.022f * settings.sizePercent / 100.0f, airflowColor});
            }
            lastAirflow = now;
        }
        if (temperature && *temperature >= heatThreshold && now - lastHeat >= heatInterval) {
            const int count = std::max(1, settings.density / 2);
            const int lifetimeMs = std::min(settings.lifetimeMs, static_cast<int>(heatLifetime.count()));
            for (int index = 0; index < count; ++index) {
                std::array<double, 3> point{
                    position[0] + (randomUnit(seed) - 0.5) * 0.7,
                    position[1] + 0.2 + randomUnit(seed) * 0.45,
                    position[2] + (randomUnit(seed) - 0.5) * 0.7};
                std::array<double, 3> velocity{
                    (randomUnit(seed) - 0.5) * 0.12,
                    0.35 + randomUnit(seed) * 0.25,
                    (randomUnit(seed) - 0.5) * 0.12};
                appendParticleLocked({point, now, std::chrono::milliseconds(lifetimeMs), velocity,
                    0.03f * settings.sizePercent / 100.0f, heatColor});
            }
            lastHeat = now;
        }
    }
    previousPosition = position;
    sampled = true;
    if (now - lastSpawn < spawnInterval) return;
    const cJSON* rows = cJSON_GetObjectItemCaseSensitive(&effects, "effects");
    const bool hasStatus = cJSON_IsArray(rows) && cJSON_GetArraySize(rows) != 0;
    const std::chrono::milliseconds lifetime(settings.lifetimeMs);
    const double liftSpeed = 0.35 / std::chrono::duration<double>(lifetime).count();
    int count = settings.density;
    uint32_t base = statusColor;
    if (!hasStatus) {
        count = std::max(1, settings.density / 2);
        base = ambientColor;
    }
    for (int index = 0; index < count; ++index) {
        std::array<double, 3> point = position;
        point[0] += (randomUnit(seed) - 0.5) * 0.55;
        point[1] += 0.25 + randomUnit(seed) * 1.45;
        point[2] += (randomUnit(seed) - 0.5) * 0.55;
        const uint32_t alpha = static_cast<uint32_t>(120 + randomUnit(seed) * 110);
        appendParticleLocked({point, now, lifetime, {0.0, liftSpeed, 0.0},
            0.018f * settings.sizePercent / 100.0f, (alpha << alphaShift) | base});
    }
    lastSpawn = now;
}

void SubtleEffects::impact(uint64_t world, std::array<double, 3> point, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!active || revision != world) return;
    std::erase_if(particles, [now](const Particle& particle) {
        return now - particle.born >= particle.lifetime;
    });
    const int count = settings.density * 2;
    const int lifetimeMs = std::min(settings.lifetimeMs, static_cast<int>(impactLifetime.count()));
    const std::chrono::milliseconds lifetime(lifetimeMs);
    for (int index = 0; index < count; ++index) {
        std::array<double, 3> position = point;
        position[0] += (randomUnit(seed) - 0.5) * 0.12;
        position[1] += (randomUnit(seed) - 0.5) * 0.12;
        position[2] += (randomUnit(seed) - 0.5) * 0.12;
        std::array<double, 3> velocity{
            (randomUnit(seed) - 0.5) * 1.8,
            0.25 + randomUnit(seed) * 0.85,
            (randomUnit(seed) - 0.5) * 1.8};
        appendParticleLocked({position, now, lifetime, velocity,
            0.026f * settings.sizePercent / 100.0f, sparkColor});
    }
}

std::array<double, 3> SubtleEffects::axis(const std::array<float, 16>& matrix, size_t row) {
    const std::array<double, 3> value{matrix[row], matrix[row + 4], matrix[row + 8]};
    const double length = std::hypot(value[0], value[1], value[2]);
    assert(length > 0);
    return {value[0] / length, value[1] / length, value[2] / length};
}

void SubtleEffects::append(uint64_t world, const std::array<float, 16>& matrix, Clock::time_point now,
    std::vector<render::Primitive>& output) const {
    std::lock_guard lock(mutex);
    if (!active || revision != world) return;
    const std::array<double, 3> right = axis(matrix, 0);
    const std::array<double, 3> up = axis(matrix, 1);
    for (const Particle& particle : particles) {
        const Clock::duration age = now - particle.born;
        if (age < Clock::duration::zero() || age >= particle.lifetime) continue;
        const double ageSeconds = std::chrono::duration<double>(age).count();
        const double progress = ageSeconds /
            std::chrono::duration<double>(particle.lifetime).count();
        const std::array<double, 3> point{
            particle.position[0] + particle.velocity[0] * ageSeconds,
            particle.position[1] + particle.velocity[1] * ageSeconds,
            particle.position[2] + particle.velocity[2] * ageSeconds};
        const uint32_t alpha = static_cast<uint32_t>(maximumAlpha * (1.0 - progress));
        const uint32_t color = (alpha << alphaShift) | (particle.color & 0x00ffffffU);
        drawParticle(point, right, up, particle.size, color, output);
    }
}

void SubtleEffects::failed(const Error& failure) {
    std::lock_guard lock(mutex);
    active = false;
    error = failure.what();
    clearLocked();
}

void SubtleEffects::appendParticleLocked(Particle particle) {
    assert(particles.size() <= maximumParticles);
    if (particles.size() == maximumParticles) particles.erase(particles.begin());
    particles.push_back(particle);
}

void SubtleEffects::clearLocked() {
    revision = 0;
    player = nullptr;
    lastSpawn = {};
    lastDust = {};
    lastAirflow = {};
    lastHeat = {};
    previousPosition = {};
    sampled = false;
    particles.clear();
}

Feature SubtleEffects::descriptor() {
    using Access = ControlAccess;
    Feature feature{"subtleEffects", "细微粒子", "视觉",
        {{"status", Access::Authorized, [](const FeatureCall& call) {
            const bool ready = call.game.clients.ready() && call.game.worlds.ready() && call.game.render.ready() &&
                call.game.camera.ready() && call.game.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial) &&
                call.game.playerEnvironment.ready(PlayerEnvironment::Kind::State) &&
                call.game.playerObservation.ready(PlayerObservation::Kind::Effects);
            return call.game.subtleEffects.status(ready);
        }}},
        {{"toggle", Access::Authorized, [](const FeatureCall& call) {
            const bool ready = call.game.clients.ready() && call.game.worlds.ready() && call.game.render.ready() &&
                call.game.camera.ready() && call.game.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial) &&
                call.game.playerEnvironment.ready(PlayerEnvironment::Kind::State) &&
                call.game.playerObservation.ready(PlayerObservation::Kind::Effects);
            return call.game.subtleEffects.toggle(ready);
        }}, {"setEnabled", Access::Authorized, [](const FeatureCall& call) {
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
            const bool ready = call.game.clients.ready() && call.game.worlds.ready() && call.game.render.ready() &&
                call.game.camera.ready() && call.game.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial) &&
                call.game.playerEnvironment.ready(PlayerEnvironment::Kind::State) &&
                call.game.playerObservation.ready(PlayerObservation::Kind::Effects);
            return call.game.subtleEffects.setEnabled(ready, cJSON_IsTrue(value));
        }}, {"configure", Access::Authorized, [](const FeatureCall& call) {
            return call.game.subtleEffects.configure(*call.args);
        }}}};
    feature.settings = SubtleEffects::schema;
    feature.scriptToggle = "toggleSubtleEffects";
    feature.renders = [](const Startup& game) { return game.subtleEffects.enabled(); };
    feature.tick = [](Startup& game, void* client) {
        if (!game.subtleEffects.enabled()) return;
        if (!game.visibleWorld || !game.authentication.authorized() || !game.worlds.ready() ||
            !game.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial) ||
            !game.playerEnvironment.ready(PlayerEnvironment::Kind::State) ||
            !game.playerObservation.ready(PlayerObservation::Kind::Effects)) {
            game.subtleEffects.leave();
            return;
        }
        void* primary = game.clients.primary(client);
        void* player = game.clients.player(primary);
        if (!player) {
            game.subtleEffects.leave();
            return;
        }
        try {
            const PlayerEnvironment::Position position = game.playerEnvironment.playerPosition(player);
            const PlayerEnvironment::Locomotion locomotion = game.playerEnvironment.locomotion(player);
            std::optional<float> temperature;
            if (game.playerEnvironment.ready(PlayerEnvironment::Kind::Blocks) &&
                game.playerEnvironment.ready(PlayerEnvironment::Kind::Climate))
                temperature = game.playerEnvironment.ambientTemperature(player, primary);
            const Json effects = game.playerObservation.sample(PlayerObservation::Kind::Effects, player, primary);
            game.subtleEffects.observe(game.worlds.revision(), player,
                {position.point[0], position.feetY, position.point[2]},
                {locomotion.onGround, locomotion.sprinting, locomotion.gliding}, temperature,
                *effects.get(), SubtleEffects::Clock::now());
        } catch (const Error& error) {
            game.subtleEffects.failed(error);
        }
    };
    feature.render = [](Startup& game, const FeatureRender& frame) {
        game.geometry.clear();
        game.subtleEffects.append(frame.world, frame.view.matrix, SubtleEffects::Clock::now(), game.geometry);
        if (game.geometry.empty()) return;
        try {
            game.worldBatch.drawGeometry(frame.view, game.geometry, frame.viewport);
        } catch (const Error& error) {
            game.subtleEffects.failed(error);
        }
    };
    feature.reset = [](Startup& game, FeatureReset reason) {
        game.subtleEffects.reset(reason == FeatureReset::Session);
    };
    return feature;
}

}
