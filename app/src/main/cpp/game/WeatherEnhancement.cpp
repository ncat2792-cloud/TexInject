#include "WeatherEnhancement.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace infinite::game {
namespace {

constexpr int32_t weatherMaxSurfaceCells = 2400;

int64_t columnKey(int32_t x, int32_t z) {
    return (static_cast<int64_t>(x) << 32) ^ static_cast<uint32_t>(z);
}

void computeNeighbours(std::vector<WeatherEnhancement::SurfaceCell>& cells) {
    std::unordered_map<int64_t, size_t> index;
    index.reserve(cells.size() * 2 + 1);
    for (size_t i = 0; i < cells.size(); ++i) index[columnKey(cells[i].x, cells[i].z)] = i;
    constexpr int32_t offsets[8][2] = {
        {-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {1, -1}, {-1, 1}, {1, 1}
    };
    for (auto& cell : cells) {
        uint8_t mask = 0;
        for (int dir = 0; dir < 8; ++dir) {
            const auto found = index.find(columnKey(cell.x + offsets[dir][0], cell.z + offsets[dir][1]));
            if (found == index.end()) continue;
            const auto& other = cells[found->second];
            if (other.water == cell.water && std::fabs(other.topY - cell.topY) < 0.05f)
                mask |= static_cast<uint8_t>(1U << dir);
        }
        cell.neighbours = mask;
    }
}

} // namespace

Json WeatherEnhancement::statusLocked(bool readyFlag) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", readyFlag);
    cJSON_AddBoolToObject(result.get(), "enabled", active);
    if (latest) {
        cJSON_AddNumberToObject(result.get(), "rainLevel", latest->rain);
        cJSON_AddNumberToObject(result.get(), "lightningLevel", latest->lightning);
        cJSON_AddNumberToObject(result.get(), "wetness", wetnessValue);
    }
    setString(result.get(), "reason", error);
    return result;
}

Json WeatherEnhancement::status(bool readyFlag) const {
    std::lock_guard lock(mutex);
    return statusLocked(readyFlag);
}

Json WeatherEnhancement::toggle(bool readyFlag) {
    std::lock_guard lock(mutex);
    active = !active;
    error.clear();
    clearLocked();
    return statusLocked(readyFlag);
}

Json WeatherEnhancement::setEnabled(bool readyFlag, bool enabledFlag) {
    std::lock_guard lock(mutex);
    active = enabledFlag;
    error.clear();
    clearLocked();
    return statusLocked(readyFlag);
}

bool WeatherEnhancement::enabled() const {
    std::lock_guard lock(mutex);
    return active;
}

float WeatherEnhancement::wetness() const {
    std::lock_guard lock(mutex);
    return wetnessValue;
}

void WeatherEnhancement::observeEnvironment(Kind kind, bool underwater) {
    std::lock_guard lock(mutex);
    if (!active) return;
    weatherKind = kind;
    isUnderwater = underwater;
}

void WeatherEnhancement::observe(uint64_t world, float rain, float lightning, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!active) return;
    if (latest && latest->world != world) clearLocked();
    const float clampedRain = std::isfinite(rain) ? std::clamp(rain, 0.0f, 1.0f) : 0.0f;
    if (lastWetnessUpdate != Clock::time_point{} && now > lastWetnessUpdate) {
        const float dt = std::min(0.25f, std::chrono::duration<float>(now - lastWetnessUpdate).count());
        if (clampedRain > 0.01f && weatherKind != Kind::Snow) {
            const float target = 0.70f + clampedRain * 0.30f;
            wetnessValue = std::min(target, wetnessValue + dt * (0.28f + clampedRain * 0.12f));
        } else {
            wetnessValue = std::max(0.0f, wetnessValue - dt * 0.08f);
        }
    }
    lastWetnessUpdate = now;
    latest = Sample{world, clampedRain, lightning, now};
}

void WeatherEnhancement::publishSurfaces(uint64_t world, int32_t centerX, int32_t centerZ,
                                         int32_t keepRadius, const std::vector<SurfaceCell>& batch) {
    std::lock_guard lock(mutex);
    if (!active || !latest || latest->world != world) return;
    surfaceCache.erase(std::remove_if(surfaceCache.begin(), surfaceCache.end(), [&](const SurfaceCell& c) {
        return std::abs(c.x - centerX) > keepRadius || std::abs(c.z - centerZ) > keepRadius;
    }), surfaceCache.end());
    std::unordered_map<int64_t, size_t> existing;
    existing.reserve(surfaceCache.size() * 2 + batch.size() + 1);
    for (size_t i = 0; i < surfaceCache.size(); ++i) existing[columnKey(surfaceCache[i].x, surfaceCache[i].z)] = i;
    for (const SurfaceCell& cell : batch) {
        const auto found = existing.find(columnKey(cell.x, cell.z));
        if (found != existing.end()) {
            surfaceCache[found->second] = cell;
        } else if (static_cast<int32_t>(surfaceCache.size()) < weatherMaxSurfaceCells) {
            existing[columnKey(cell.x, cell.z)] = surfaceCache.size();
            surfaceCache.push_back(cell);
        }
    }
    computeNeighbours(surfaceCache);
}

std::optional<WeatherEnhancement::Frame> WeatherEnhancement::frame(uint64_t world, Clock::time_point now) const {
    std::lock_guard lock(mutex);
    if (!active || !latest || latest->world != world || now - latest->time > sampleLifetime) return {};
    if (latest->rain == 0 && latest->lightning == 0) return {};
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(latest->time.time_since_epoch()).count();
    return Frame{latest->rain, latest->lightning, static_cast<float>((ms % 3600000LL) * 0.001)};
}

std::optional<WeatherEnhancement::Scene> WeatherEnhancement::scene(uint64_t world, Clock::time_point now) const {
    std::lock_guard lock(mutex);
    if (!active || !latest || latest->world != world || now - latest->time > sampleLifetime) return {};
    if (isUnderwater) return {};
    if (latest->rain <= 0.01f && wetnessValue <= 0.01f) return {};
    return Scene{world, weatherKind, latest->rain, wetnessValue, isUnderwater, surfaceCache};
}

void WeatherEnhancement::reset(bool session) {
    std::lock_guard lock(mutex);
    if (session) active = false;
    error.clear();
    clearLocked();
}

void WeatherEnhancement::leave() {
    std::lock_guard lock(mutex);
    clearLocked();
}

void WeatherEnhancement::failed(const Error& failure) {
    std::lock_guard lock(mutex);
    active = false;
    error = failure.what();
    clearLocked();
}

void WeatherEnhancement::clearLocked() {
    latest.reset();
    wetnessValue = 0.0f;
    weatherKind = Kind::Clear;
    isUnderwater = false;
    lastWetnessUpdate = {};
    surfaceCache.clear();
}

}
