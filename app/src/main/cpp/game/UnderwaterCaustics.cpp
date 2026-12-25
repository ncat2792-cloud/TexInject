#include "UnderwaterCaustics.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace infinite::game {
namespace {

constexpr size_t maxPatches = 640;
constexpr size_t maxShafts = 64;

uint32_t mixSeed(uint32_t v) {
    v ^= v >> 16U; v *= 0x7feb352dU;
    v ^= v >> 15U; v *= 0x846ca68bU;
    return v ^ (v >> 16U);
}

float unitSeed(uint32_t v) { return static_cast<float>(mixSeed(v) & 0x00ffffffU) / 16777216.0f; }

int64_t columnKey(int32_t x, int32_t z) {
    return (static_cast<int64_t>(x) << 32) ^ static_cast<uint32_t>(z);
}

} // namespace

Json UnderwaterCaustics::statusLocked(bool readyFlag) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", readyFlag);
    cJSON_AddBoolToObject(result.get(), "enabled", active);
    if (latest) cJSON_AddBoolToObject(result.get(), "underwater", latest->underwater);
    setString(result.get(), "reason", error);
    return result;
}

Json UnderwaterCaustics::status(bool readyFlag) const {
    std::lock_guard lock(mutex);
    return statusLocked(readyFlag);
}

Json UnderwaterCaustics::toggle(bool readyFlag) {
    std::lock_guard lock(mutex);
    active = !active;
    error.clear();
    clearLocked();
    return statusLocked(readyFlag);
}

Json UnderwaterCaustics::setEnabled(bool readyFlag, bool enabledFlag) {
    std::lock_guard lock(mutex);
    active = enabledFlag;
    error.clear();
    clearLocked();
    return statusLocked(readyFlag);
}

bool UnderwaterCaustics::enabled() const {
    std::lock_guard lock(mutex);
    return active;
}

void UnderwaterCaustics::observe(uint64_t world, bool underwater, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!active) return;
    if (latest && latest->world != world) clearLocked();
    latest = Sample{world, underwater, now};
}

void UnderwaterCaustics::publishScan(uint64_t world, int32_t centerX, int32_t centerZ, int32_t keepRadius,
                                     float daylight, bool directSun, std::array<float, 3> sunTravel,
                                     const std::vector<FloorPatch>& batch) {
    std::lock_guard lock(mutex);
    if (!active || !latest || latest->world != world) return;
    daylightValue = daylight;
    directSunValue = directSun;
    sunTravelDir = sunTravel;
    patches.erase(std::remove_if(patches.begin(), patches.end(), [&](const FloorPatch& p) {
        return std::abs(p.x - centerX) > keepRadius || std::abs(p.z - centerZ) > keepRadius;
    }), patches.end());
    std::unordered_map<int64_t, size_t> existing;
    existing.reserve(patches.size() * 2 + batch.size() + 1);
    for (size_t i = 0; i < patches.size(); ++i) existing[columnKey(patches[i].x, patches[i].z)] = i;
    for (const FloorPatch& p : batch) {
        const auto found = existing.find(columnKey(p.x, p.z));
        if (found != existing.end()) patches[found->second] = p;
        else if (patches.size() < maxPatches) {
            existing[columnKey(p.x, p.z)] = patches.size();
            patches.push_back(p);
        }
    }
    shafts.clear();
    if (!directSun || sunTravel[1] >= -0.05f) return;
    for (const FloorPatch& p : patches) {
        if (shafts.size() >= maxShafts) break;
        const float depth = p.surfaceY - p.bottomY;
        if (depth < 1.2f || depth > 22.0f) continue;
        const uint32_t seed = mixSeed(static_cast<uint32_t>(p.x) * 0x9e3779b9U ^
                                      static_cast<uint32_t>(p.z) * 0x85ebca6bU);
        if (unitSeed(seed + 5U) < 0.84f) continue;
        const float travel = std::min(18.0f, depth / std::fabs(sunTravel[1]));
        const float bottomY = std::max(p.bottomY, p.surfaceY + sunTravel[1] * travel);
        const float actualLen = (bottomY - p.surfaceY) / sunTravel[1];
        shafts.push_back({
            p.x, p.z, p.surfaceY, bottomY,
            sunTravel[0] * actualLen, sunTravel[2] * actualLen,
            0.25f + unitSeed(seed + 13U) * 0.50f,
            0.25f + unitSeed(seed + 19U) * 0.50f,
            0.07f + unitSeed(seed + 29U) * 0.08f
        });
    }
}

std::optional<UnderwaterCaustics::Frame> UnderwaterCaustics::frame(uint64_t world, Clock::time_point now) const {
    std::lock_guard lock(mutex);
    if (!active || !latest || latest->world != world || !latest->underwater ||
        now - latest->time > sampleLifetime) return {};
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(latest->time.time_since_epoch()).count();
    return Frame{static_cast<float>((ms % 3600000LL) * 0.001)};
}

std::optional<UnderwaterCaustics::Scene> UnderwaterCaustics::scene(uint64_t world, Clock::time_point now) const {
    std::lock_guard lock(mutex);
    if (!active || !latest || latest->world != world || !latest->underwater ||
        now - latest->time > sampleLifetime) return {};
    if (patches.empty() && shafts.empty()) return {};
    return Scene{world, daylightValue, directSunValue, sunTravelDir, patches, shafts};
}

void UnderwaterCaustics::reset(bool session) {
    std::lock_guard lock(mutex);
    if (session) active = false;
    error.clear();
    clearLocked();
}

void UnderwaterCaustics::leave() {
    std::lock_guard lock(mutex);
    clearLocked();
}

void UnderwaterCaustics::failed(const Error& failure) {
    std::lock_guard lock(mutex);
    active = false;
    error = failure.what();
    clearLocked();
}

void UnderwaterCaustics::clearLocked() {
    latest.reset();
    patches.clear();
    shafts.clear();
}

}
