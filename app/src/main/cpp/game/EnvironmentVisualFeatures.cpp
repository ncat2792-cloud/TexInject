#include "EnvironmentVisualFeatures.h"
#include "BlockData.h"
#include "Startup.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace infinite::game {
namespace {

constexpr int32_t weatherScanRadius = 22;
constexpr int32_t weatherScanDiameter = weatherScanRadius * 2 + 1;
constexpr size_t weatherColumnTotal = static_cast<size_t>(weatherScanDiameter * weatherScanDiameter);
constexpr size_t weatherColumnsPerTick = 96;
constexpr float snowTemperatureThreshold = 0.15f;

constexpr int32_t causticsRadius = 12;
constexpr int32_t causticsDiameter = causticsRadius * 2 + 1;
constexpr size_t causticsColumnTotal = static_cast<size_t>(causticsDiameter * causticsDiameter);
constexpr size_t causticsColumnsPerTick = 64;
constexpr int32_t dayTicks = 24000;

struct ScanCursor {
    uint64_t world = 0;
    int32_t centerX = 0;
    int32_t centerZ = 0;
    size_t cursor = 0;
};
ScanCursor weatherCursor{};
ScanCursor causticsCursor{};

std::string_view stripVanilla(std::string_view name) {
    constexpr std::string_view prefix = "minecraft:";
    if (name.starts_with(prefix)) name.remove_prefix(prefix.size());
    return name;
}

bool isWaterName(std::string_view raw) {
    const std::string_view name = stripVanilla(raw);
    return name == "water" || name == "flowing_water" || name == "bubble_column";
}

bool isFloraName(std::string_view raw) {
    const std::string_view name = stripVanilla(raw);
    return name == "seagrass" || name == "kelp" || name == "sea_pickle" || name.find("coral") != name.npos;
}

bool isOpenAir(std::string_view raw) {
    const std::string_view name = stripVanilla(raw);
    return name == "air" || name == "cave_air" || name == "void_air" ||
        name == "structure_void" || name == "light_block" || name.starts_with("light_block_");
}

} // namespace

bool EnvironmentVisualFeatures::weatherReady(const Startup& game) {
    using Kind = PlayerEnvironment::Kind;
    return game.clients.ready() && game.worlds.ready() && game.camera.ready() && game.render.ready() &&
        game.playerEnvironment.ready(Kind::Spatial) && game.playerEnvironment.ready(Kind::Clock) &&
        game.playerEnvironment.ready(Kind::Blocks);
}

bool EnvironmentVisualFeatures::causticsReady(const Startup& game) {
    using Kind = PlayerEnvironment::Kind;
    return game.clients.ready() && game.worlds.ready() && game.camera.ready() && game.render.ready() &&
        game.playerEnvironment.ready(Kind::Spatial) && game.playerEnvironment.ready(Kind::Blocks);
}

void EnvironmentVisualFeatures::scanWeatherColumns(Startup& game, void* player, void* client, uint64_t world) {
    void* dim = reinterpret_cast<void*(*)(void*)>(game.playerEnvironment.dimension)(player);
    if (!dim) return;
    const auto source = game.playerEnvironment.openBlocks(client, dim);
    if (!source.source) return;
    const PlayerEnvironment::Position pos = game.playerEnvironment.playerPosition(player);
    const int32_t cx = static_cast<int32_t>(std::floor(pos.point[0]));
    const int32_t cz = static_cast<int32_t>(std::floor(pos.point[2]));
    const int32_t playerY = static_cast<int32_t>(std::floor(pos.feetY));
    const int32_t maxY = std::min<int32_t>(source.maximum - 1, playerY + 48);
    const int32_t minY = std::max<int32_t>(source.minimum, playerY - 24);
    if (weatherCursor.world != world || std::abs(cx - weatherCursor.centerX) >= 4 ||
        std::abs(cz - weatherCursor.centerZ) >= 4) {
        weatherCursor = {world, cx, cz, 0};
    }
    std::vector<WeatherEnhancement::SurfaceCell> batch;
    batch.reserve(weatherColumnsPerTick);
    for (size_t step = 0; step < weatherColumnsPerTick; ++step) {
        const size_t idx = weatherCursor.cursor++ % weatherColumnTotal;
        const int32_t wx = weatherCursor.centerX + static_cast<int32_t>(idx % weatherScanDiameter) - weatherScanRadius;
        const int32_t wz = weatherCursor.centerZ + static_cast<int32_t>(idx / weatherScanDiameter) - weatherScanRadius;
        bool blockedHigh = false;
        const int32_t skyProbeTop = std::min<int32_t>(source.maximum - 1, maxY + 32);
        for (int32_t y = skyProbeTop; y > maxY; y -= 2) {
            const auto v = game.playerEnvironment.readBlock(source, {wx, y, wz});
            if (!v.block) break;
            const void* legacy = field<const void*>(v.block, abi::PlayerEnvironment_blockLegacy);
            if (legacy && !isOpenAir(blockName(legacy))) { blockedHigh = true; break; }
        }
        if (blockedHigh) continue;
        for (int32_t y = maxY; y >= minY; --y) {
            const auto v = game.playerEnvironment.readBlock(source, {wx, y, wz});
            if (!v.block) break;
            const void* legacy = field<const void*>(v.block, abi::PlayerEnvironment_blockLegacy);
            if (!legacy) continue;
            const std::string_view name = blockName(legacy);
            if (isOpenAir(name)) continue;
            const bool water = isWaterName(name);
            batch.push_back({wx, wz, water ? static_cast<float>(y) + 0.875f : static_cast<float>(y) + 1.0f, water, 0});
            break;
        }
    }
    game.weatherEnhancement.publishSurfaces(world, cx, cz, weatherScanRadius + 2, batch);
}

void EnvironmentVisualFeatures::scanCausticsColumns(Startup& game, void* player, void* client, uint64_t world) {
    void* dim = reinterpret_cast<void*(*)(void*)>(game.playerEnvironment.dimension)(player);
    if (!dim) return;
    const auto source = game.playerEnvironment.openBlocks(client, dim);
    if (!source.source) return;
    const PlayerEnvironment::Position pos = game.playerEnvironment.playerPosition(player);
    const int32_t cx = static_cast<int32_t>(std::floor(pos.point[0]));
    const int32_t cy = static_cast<int32_t>(std::floor(pos.point[1]));
    const int32_t cz = static_cast<int32_t>(std::floor(pos.point[2]));

    float daylight = 0.55f;
    bool directSun = false;
    std::array<float, 3> sunTravel{0.0f, -1.0f, 0.0f};
    if (game.playerEnvironment.ready(PlayerEnvironment::Kind::Clock)) {
        if (const std::optional<int32_t> clock = game.playerEnvironment.readClock(dim)) {
            double phase = static_cast<double>(*clock) / dayTicks - 0.25;
            phase -= std::floor(phase);
            phase += (0.5 - 0.5 * std::cos(phase * std::numbers::pi) - phase) / 3.0;
            const double angle = phase * 2.0 * std::numbers::pi;
            const float sx = static_cast<float>(-std::sin(angle));
            const float sy = static_cast<float>(std::cos(angle));
            const float height = std::clamp(sy / 0.45f, 0.0f, 1.0f);
            daylight = height * height * (3.0f - 2.0f * height);
            const std::optional<std::array<float, 2>> w = game.playerEnvironment.weather(player);
            directSun = sy > 0.06f && daylight > 0.05f && (!w || (*w)[0] < 0.15f);
            if (directSun) {
                const float len = std::hypot(sx, sy);
                if (len > 0.01f) sunTravel = {-sx / len, -sy / len, 0.0f};
            }
        }
    }
    if (causticsCursor.world != world || std::abs(cx - causticsCursor.centerX) >= 3 ||
        std::abs(cz - causticsCursor.centerZ) >= 3) {
        causticsCursor = {world, cx, cz, 0};
    }

    std::vector<UnderwaterCaustics::FloorPatch> batch;
    batch.reserve(causticsColumnsPerTick);
    const int32_t maxUp = std::min<int32_t>(source.maximum - 1, cy + 28);
    const int32_t minDown = std::max<int32_t>(source.minimum, cy - 22);
    for (size_t step = 0; step < causticsColumnsPerTick; ++step) {
        const size_t idx = causticsCursor.cursor++ % causticsColumnTotal;
        const int32_t wx = causticsCursor.centerX + static_cast<int32_t>(idx % causticsDiameter) - causticsRadius;
        const int32_t wz = causticsCursor.centerZ + static_cast<int32_t>(idx / causticsDiameter) - causticsRadius;
        int32_t waterY = cy;
        bool inWater = false;
        for (int32_t dy = 0; dy <= 4 && !inWater; ++dy) {
            for (const int32_t probe : {cy + dy, cy - dy}) {
                if (probe < minDown || probe > maxUp) continue;
                const auto v = game.playerEnvironment.readBlock(source, {wx, probe, wz});
                if (!v.block) continue;
                const void* legacy = field<const void*>(v.block, abi::PlayerEnvironment_blockLegacy);
                if (legacy && isWaterName(blockName(legacy))) { waterY = probe; inWater = true; break; }
            }
        }
        if (!inWater) continue;
        int32_t surfaceY = waterY;
        bool openSky = false;
        for (int32_t y = waterY; y <= maxUp; ++y) {
            const auto v = game.playerEnvironment.readBlock(source, {wx, y, wz});
            if (!v.block) break;
            const void* legacy = field<const void*>(v.block, abi::PlayerEnvironment_blockLegacy);
            if (!legacy) break;
            const std::string_view name = blockName(legacy);
            if (isWaterName(name) || isFloraName(name)) { surfaceY = y; continue; }
            if (isOpenAir(name)) openSky = true;
            break;
        }
        if (!openSky) continue;
        for (int32_t y = surfaceY + 2; y <= std::min<int32_t>(source.maximum - 1, surfaceY + 24); y += 2) {
            const auto v = game.playerEnvironment.readBlock(source, {wx, y, wz});
            if (!v.block) break;
            const void* legacy = field<const void*>(v.block, abi::PlayerEnvironment_blockLegacy);
            if (legacy && !isOpenAir(blockName(legacy))) { openSky = false; break; }
        }
        if (!openSky) continue;
        for (int32_t y = waterY; y >= minDown; --y) {
            const auto v = game.playerEnvironment.readBlock(source, {wx, y, wz});
            if (!v.block) break;
            const void* legacy = field<const void*>(v.block, abi::PlayerEnvironment_blockLegacy);
            if (!legacy) break;
            const std::string_view name = blockName(legacy);
            if (isWaterName(name) || isFloraName(name)) continue;
            batch.push_back({wx, wz, static_cast<float>(y) + 1.018f, static_cast<float>(surfaceY) + 0.875f});
            break;
        }
    }
    game.underwaterCaustics.publishScan(world, cx, cz, causticsRadius + 1, daylight, directSun, sunTravel, batch);
}

Feature EnvironmentVisualFeatures::weather() {
    Feature feature{"weatherEnhancement", "天气增强", "环境",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.weatherEnhancement.status(weatherReady(call.game));
        }}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.weatherEnhancement.toggle(weatherReady(call.game));
        }}, {"setEnabled", ControlAccess::Authorized, [](const FeatureCall& call) {
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
            return call.game.weatherEnhancement.setEnabled(weatherReady(call.game), cJSON_IsTrue(value));
        }}}};
    feature.scriptToggle = "toggleWeatherEnhancement";
    feature.tick = [](Startup& game, void* gameObject) {
        if (!game.weatherEnhancement.enabled()) return;
        if (!game.visibleWorld || !game.authentication.authorized() || !weatherReady(game)) {
            game.weatherEnhancement.leave();
            return;
        }
        void* client = game.clients.primary(gameObject);
        void* player = client ? game.clients.player(client) : nullptr;
        if (!player) { game.weatherEnhancement.leave(); return; }
        try {
            const std::optional<std::array<float, 2>> levels = game.playerEnvironment.weather(player);
            if (!levels) { game.weatherEnhancement.leave(); return; }
            const bool underwater = game.playerEnvironment.headInWater(player);
            WeatherEnhancement::Kind kind = WeatherEnhancement::Kind::Clear;
            if ((*levels)[0] > 0.01f) {
                const std::optional<float> temp = game.playerEnvironment.ready(PlayerEnvironment::Kind::Climate)
                    ? game.playerEnvironment.ambientTemperature(player, client) : std::nullopt;
                kind = (temp && *temp < snowTemperatureThreshold)
                    ? WeatherEnhancement::Kind::Snow : WeatherEnhancement::Kind::Rain;
            }
            game.weatherEnhancement.observeEnvironment(kind, underwater);
            const uint64_t world = game.worlds.revision();
            game.weatherEnhancement.observe(world, (*levels)[0], (*levels)[1], WeatherEnhancement::Clock::now());
            if (!underwater && ((*levels)[0] > 0.01f || game.weatherEnhancement.wetness() > 0.01f))
                scanWeatherColumns(game, player, client, world);
        } catch (const Error& failure) { game.weatherEnhancement.failed(failure); }
    };
    feature.renders = [](const Startup& game) { return game.weatherEnhancement.enabled(); };
    feature.render = [](Startup& game, const FeatureRender& frame) {
        const auto now = WeatherEnhancement::Clock::now();
        const std::optional<WeatherEnhancement::Scene> current = game.weatherEnhancement.scene(frame.world, now);
        if (!current) return;
        const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
        try { game.worldBatch.drawWeatherScene(frame.view, *current, nowMs, 1.0f, 1.0f); }
        catch (const Error& failure) { game.weatherEnhancement.failed(failure); }
    };
    feature.reset = [](Startup& game, FeatureReset reason) {
        weatherCursor = {};
        game.weatherEnhancement.reset(reason == FeatureReset::Session);
    };
    return feature;
}

Feature EnvironmentVisualFeatures::caustics() {
    Feature feature{"underwaterCaustics", "水下焦散", "环境",
        {{"status", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.underwaterCaustics.status(causticsReady(call.game));
        }}},
        {{"toggle", ControlAccess::Authorized, [](const FeatureCall& call) {
            return call.game.underwaterCaustics.toggle(causticsReady(call.game));
        }}, {"setEnabled", ControlAccess::Authorized, [](const FeatureCall& call) {
            const cJSON* value = cJSON_GetObjectItemCaseSensitive(call.args, "enabled");
            if (!cJSON_IsBool(value)) throw Error("invalid_argument", "enabled 必须为布尔值");
            return call.game.underwaterCaustics.setEnabled(causticsReady(call.game), cJSON_IsTrue(value));
        }}}};
    feature.scriptToggle = "toggleUnderwaterCaustics";
    feature.tick = [](Startup& game, void* gameObject) {
        if (!game.underwaterCaustics.enabled()) return;
        if (!game.visibleWorld || !game.authentication.authorized() || !causticsReady(game)) {
            game.underwaterCaustics.leave();
            return;
        }
        void* client = game.clients.primary(gameObject);
        void* player = client ? game.clients.player(client) : nullptr;
        if (!player) { game.underwaterCaustics.leave(); return; }
        const uint64_t world = game.worlds.revision();
        const bool underwater = game.playerEnvironment.headInWater(player);
        game.underwaterCaustics.observe(world, underwater, UnderwaterCaustics::Clock::now());
        if (underwater) {
            try { scanCausticsColumns(game, player, client, world); }
            catch (const Error& failure) { game.underwaterCaustics.failed(failure); }
        }
    };
    feature.renders = [](const Startup& game) { return game.underwaterCaustics.enabled(); };
    feature.render = [](Startup& game, const FeatureRender& frame) {
        const auto now = UnderwaterCaustics::Clock::now();
        const std::optional<UnderwaterCaustics::Scene> current = game.underwaterCaustics.scene(frame.world, now);
        if (!current) return;
        const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
        try { game.worldBatch.drawUnderwaterScene(frame.view, *current, nowMs); }
        catch (const Error& failure) { game.underwaterCaustics.failed(failure); }
    };
    feature.reset = [](Startup& game, FeatureReset reason) {
        causticsCursor = {};
        game.underwaterCaustics.reset(reason == FeatureReset::Session);
    };
    return feature;
}

}
