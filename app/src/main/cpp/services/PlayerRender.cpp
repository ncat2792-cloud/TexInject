#include "PlayerRender.h"
#include <algorithm>
#include <cmath>

namespace infinite {
namespace {

constexpr double sampleExpiryMs = 650.0;
constexpr float minBorderPx = 1.2f;
constexpr float maxBorderPx = 4.5f;
constexpr float minGlowPadPx = 2.5f;
constexpr float maxGlowPadPx = 14.0f;
constexpr uint64_t startJumpingBit = uint64_t{1} << 31;
constexpr uint8_t hurtEventCode = 2;
constexpr std::chrono::milliseconds hurtCooldown{500};
constexpr std::chrono::milliseconds effectLifetime{PlayerRender::lifetimeMs};

bool readVarUInt64(std::string_view& data, uint64_t& out) {
    uint64_t value = 0;
    unsigned shift = 0;
    while (!data.empty() && shift < 64) {
        const uint8_t byte = static_cast<uint8_t>(data.front());
        data.remove_prefix(1);
        value |= static_cast<uint64_t>(byte & 0x7fU) << shift;
        if ((byte & 0x80U) == 0) {
            out = value;
            return true;
        }
        shift += 7;
    }
    return false;
}

bool isLocalHurtBody(std::string_view body, uint64_t playerRuntimeId) {
    if (!playerRuntimeId) return false;
    uint64_t actorId = 0;
    if (!readVarUInt64(body, actorId) || actorId != playerRuntimeId || body.empty()) return false;
    const uint8_t event = static_cast<uint8_t>(body.front());
    body.remove_prefix(1);
    if (event != hurtEventCode) return false;
    uint64_t extra = 0;
    return readVarUInt64(body, extra) && body.empty();
}

} // namespace

Json PlayerRender::schema() {
    Json fields(cJSON_CreateArray(), cJSON_Delete);
    for (const Field& field : {fill, wave, halo}) {
        cJSON* row = cJSON_CreateObject();
        cJSON_AddItemToArray(fields.get(), row);
        setString(row, "key", field.key);
        setString(row, "label", field.label);
        setString(row, "type", "number");
        cJSON_AddNumberToObject(row, "min", field.minimum);
        cJSON_AddNumberToObject(row, "max", field.maximum);
        cJSON_AddNumberToObject(row, "default", field.initial);
    }
    return fields;
}

double PlayerRender::setting(const cJSON& request, const Field& field) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(&request, field.key);
    if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble) || item->valuedouble < field.minimum ||
        item->valuedouble > field.maximum)
        throw Error("invalid_argument", std::string(field.label) + " 超出允许范围");
    return item->valuedouble;
}

Json PlayerRender::statusLocked(bool ready) const {
    Json result = object();
    cJSON_AddBoolToObject(result.get(), "ready", ready);
    cJSON_AddBoolToObject(result.get(), "enabled", active);
    cJSON_AddNumberToObject(result.get(), fill.key, fillValue);
    cJSON_AddNumberToObject(result.get(), wave.key, waveValue);
    cJSON_AddNumberToObject(result.get(), halo.key, haloRadius);
    setString(result.get(), "reason", error);
    return result;
}

Json PlayerRender::status(bool ready) const {
    std::lock_guard lock(mutex);
    return statusLocked(ready);
}

void PlayerRender::clearRuntimeLocked() {
    updated = {};
    started = {};
    revision = 0;
    localRuntimeId = 0;
    groundSampled = false;
    seenJumpTick = false;
    lastJumpTick = 0;
    hasLastHurt = false;
    lastHurtAccepted = {};
    pendingHurts.clear();
    notices.clear();
    effects.clear();
    firstNewEffect = 0;
    awaitingPose = false;
}

Json PlayerRender::toggle(bool ready) {
    std::lock_guard lock(mutex);
    if (!active && !ready) throw Error("feature_unavailable", "玩家渲染需要玩家位置、相机和世界渲染");
    active = !active;
    if (active) error.clear();
    else clearRuntimeLocked();
    return statusLocked(ready);
}

Json PlayerRender::setEnabled(bool ready, bool next) {
    if (next && !ready) throw Error("feature_unavailable", "玩家渲染需要玩家位置、相机和世界渲染");
    std::lock_guard lock(mutex);
    active = next;
    if (active) error.clear();
    else clearRuntimeLocked();
    return statusLocked(ready);
}

void PlayerRender::configure(const cJSON& request) {
    const double nextFill = setting(request, fill);
    const double nextWave = setting(request, wave);
    const double nextHalo = setting(request, halo);
    std::lock_guard lock(mutex);
    fillValue = nextFill;
    waveValue = nextWave;
    haloRadius = nextHalo;
}

void PlayerRender::pushNoticeLocked(Notice notice) {
    if (notices.size() >= maxEffects) {
        const auto keep = std::remove_if(notices.begin(), notices.end(), [&](const Notice& old) {
            return notice.born - old.born >= effectLifetime;
        });
        notices.erase(keep, notices.end());
    }
    if (notices.size() < maxEffects) notices.push_back(notice);
}

void PlayerRender::observe(uint64_t world, std::array<double, 3> feet, Clock::time_point now) {
    if (!std::isfinite(feet[0]) || !std::isfinite(feet[1]) || !std::isfinite(feet[2]))
        throw Error("player_position", "玩家位置无效");
    std::lock_guard lock(mutex);
    if (!active) return;
    if (revision != world) clearRuntimeLocked();
    revision = world;
    position = feet;
    if (started == Clock::time_point{}) started = now;
    updated = now;
}

void PlayerRender::observeMovement(uint64_t world, bool onGround, std::array<float, 3> feet, uint64_t runtimeId,
    Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!active) return;
    if (revision != world) clearRuntimeLocked();
    revision = world;
    if (runtimeId != 0) localRuntimeId = runtimeId;
    if (onGround) {
        groundFeet = feet;
        groundSampled = true;
    }
    for (const Clock::time_point hurtTime : pendingHurts) {
        if (now >= hurtTime && now - hurtTime < effectLifetime) pushNoticeLocked({hurtTime, feet, false});
    }
    pendingHurts.clear();
}

void PlayerRender::observeJumpPacket(uint64_t flags, uint64_t tick, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!active || !revision) return;
    if (seenJumpTick && tick <= lastJumpTick) return;
    lastJumpTick = tick;
    seenJumpTick = true;
    if ((flags & startJumpingBit) == 0 || !groundSampled) return;
    pushNoticeLocked({now, groundFeet, true});
}

void PlayerRender::observeHurtPacket(uint64_t world, std::string_view packetBody, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!active || revision != world || !isLocalHurtBody(packetBody, localRuntimeId)) return;
    if (hasLastHurt && now >= lastHurtAccepted && now - lastHurtAccepted < hurtCooldown) return;
    hasLastHurt = true;
    lastHurtAccepted = now;
    if (pendingHurts.size() >= 2) pendingHurts.erase(pendingHurts.begin());
    pendingHurts.push_back(now);
}

bool PlayerRender::beginRenderFrame(uint64_t world, Clock::time_point now) {
    std::lock_guard lock(mutex);
    if (!active || revision != world) {
        effects.clear();
        firstNewEffect = 0;
        awaitingPose = false;
        return false;
    }
    const auto dead = std::remove_if(effects.begin(), effects.end(), [&](const Effect& e) {
        return now < e.born || now - e.born >= effectLifetime || (!e.jump && !e.pose);
    });
    effects.erase(dead, effects.end());
    firstNewEffect = effects.size();
    for (const Notice& notice : notices) {
        if (effects.size() >= maxEffects) break;
        if (now >= notice.born && now - notice.born < effectLifetime)
            effects.push_back({notice.born, notice.jump, notice.feet, {}});
    }
    notices.clear();
    awaitingPose = effects.size() > firstNewEffect;
    return awaitingPose;
}

void PlayerRender::finishPoseCapture(std::shared_ptr<FrozenPose> pose) {
    std::lock_guard lock(mutex);
    if (!awaitingPose) return;
    awaitingPose = false;
    if (pose) {
        for (size_t i = firstNewEffect; i < effects.size(); ++i) effects[i].pose = pose;
    } else if (firstNewEffect < effects.size()) {
        // First-person view draws no body; avoid burning hurt cooldown on an invisible hit.
        bool missedHurt = false;
        Clock::time_point latestMissed{};
        bool hasVisible = false;
        Clock::time_point lastVisible{};
        for (size_t i = 0; i < effects.size(); ++i) {
            if (!effects[i].jump && effects[i].pose) {
                if (!hasVisible || effects[i].born > lastVisible) {
                    hasVisible = true;
                    lastVisible = effects[i].born;
                }
            } else if (!effects[i].jump && i >= firstNewEffect) {
                if (!missedHurt || effects[i].born > latestMissed) {
                    missedHurt = true;
                    latestMissed = effects[i].born;
                }
            }
        }
        if (missedHurt && hasLastHurt && lastHurtAccepted == latestMissed) {
            hasLastHurt = hasVisible;
            lastHurtAccepted = lastVisible;
        }
    }
    firstNewEffect = effects.size();
}

bool PlayerRender::hasRenderWork(uint64_t world) const {
    std::lock_guard lock(mutex);
    return active && revision == world && !effects.empty();
}

std::optional<PlayerRender::RenderFrame> PlayerRender::renderFrame(
    uint64_t world, Clock::time_point now, Appearance appearance) const {
    std::lock_guard lock(mutex);
    if (!active || revision != world || effects.empty()) return std::nullopt;
    std::vector<Effect> live;
    live.reserve(effects.size());
    for (const Effect& e : effects) {
        if (now >= e.born && now - e.born < effectLifetime && (e.jump || e.pose)) live.push_back(e);
    }
    if (live.empty()) return std::nullopt;
    const float scaledHalo = std::clamp(static_cast<float>(haloRadius * 8.9 * appearance.scale), 3.0f, 36.0f);
    return RenderFrame{
        0xff000000U | (appearance.color & 0x00ffffffU),
        static_cast<float>(appearance.glow),
        static_cast<float>(fillValue),
        static_cast<float>(waveValue),
        scaledHalo,
        std::move(live)
    };
}

std::optional<PlayerRender::SilhouetteStyle> PlayerRender::silhouette(
    uint64_t world, Clock::time_point now, Appearance appearance) const {
    std::lock_guard lock(mutex);
    if (!active || revision != world || appearance.glow <= 0.0) return std::nullopt;
    const double age = std::chrono::duration<double, std::milli>(now - updated).count();
    if (age > sampleExpiryMs || age < 0.0) return std::nullopt;
    const float scaledHalo = static_cast<float>(haloRadius * appearance.scale);
    const float borderPx = std::clamp(1.2f + scaledHalo * 0.65f, minBorderPx, maxBorderPx);
    const float glowPadPx = std::clamp(scaledHalo * 2.8f, minGlowPadPx, maxGlowPadPx);
    const float phase = static_cast<float>(std::chrono::duration<double>(now - started).count());
    return SilhouetteStyle{
        0xff000000U | (appearance.color & 0x00ffffffU),
        static_cast<float>(fillValue),
        static_cast<float>(waveValue),
        borderPx,
        glowPadPx,
        static_cast<float>(appearance.glow),
        phase
    };
}

void PlayerRender::reset(bool session) {
    std::lock_guard lock(mutex);
    clearRuntimeLocked();
    if (session) {
        active = false;
        error.clear();
    }
}

void PlayerRender::fail(const Error& failure) {
    std::lock_guard lock(mutex);
    error = failure.what();
}

bool PlayerRender::enabled() const {
    std::lock_guard lock(mutex);
    return active;
}

}
