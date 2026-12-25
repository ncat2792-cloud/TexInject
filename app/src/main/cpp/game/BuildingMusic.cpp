#include "BuildingFeature.h"
#include "Startup.h"
#include "building/CommandMusic.h"
#include "core/Json.h"
#include "formats/Midi.h"

#include <array>
#include <cassert>
#include <climits>
#include <memory>
#include <chrono>

namespace infinite::game {
namespace {
std::array<int32_t, 3> musicOrigin(const cJSON& arguments) {
    const std::array<const char*, 3> keys{"x", "y", "z"};
    std::array<int32_t, 3> result{};
    for (size_t axis = 0; axis < result.size(); ++axis) {
        const int64_t value = integerField(&arguments, keys[axis]);
        if (value < INT32_MIN || value > INT32_MAX)
            throw Error("music_origin", "命令音乐坐标超出游戏范围");
        result[axis] = static_cast<int32_t>(value);
    }
    return result;
}

Json playbackStatus(const MusicPlayback::Status& status) {
    Json result = object();
    setString(result.get(), "state", MusicPlayback::name(status.state));
    setString(result.get(), "sequence", std::to_string(status.sequence));
    cJSON_AddNumberToObject(result.get(), "submitted", status.submitted);
    cJSON_AddNumberToObject(result.get(), "total", status.total);
    setString(result.get(), "elapsedTicks", std::to_string(status.elapsedTicks));
    setString(result.get(), "durationTicks", std::to_string(status.durationTicks));
    setString(result.get(), "error", status.error);
    return result;
}
}

Json BuildingFeature::loadMusic(const cJSON& arguments, std::span<const uint8_t> input) {
    const formats::Midi midi = formats::readMidi(input);
    std::shared_ptr<const building::CommandMusicPlan> next = std::make_shared<building::CommandMusicPlan>(
        building::compileCommandMusic(midi, musicOrigin(arguments)));
    Json report = building::commandMusicJson(midi, *next, true);
    const std::string encoded = encode(report.get());
    Json summary = building::commandMusicJson(midi, *next, false);
    cJSON_AddBoolToObject(summary.get(), "ready", true);
    std::lock_guard lock(mutex);
    if (playback.busy()) throw Error("music_busy", "命令音乐播放完成或停止后才能载入新 MIDI");
    musicPlan = std::move(next);
    musicOutput = std::make_shared<const std::string>(encoded);
    musicStatus = std::move(summary);
    return Json(cJSON_Duplicate(musicStatus.get(), true), cJSON_Delete);
}

Json BuildingFeature::music() const {
    std::lock_guard lock(mutex);
    if (!musicStatus) {
        Json result = object();
        cJSON_AddBoolToObject(result.get(), "ready", false);
        return result;
    }
    return Json(cJSON_Duplicate(musicStatus.get(), true), cJSON_Delete);
}

Json BuildingFeature::saveMusic(std::string& output) const {
    std::shared_ptr<const std::string> encoded;
    {
        std::lock_guard lock(mutex);
        encoded = musicOutput;
    }
    if (!encoded) throw Error("music_unavailable", "尚未载入 MIDI 音乐");
    output = *encoded;
    Json result = object();
    setString(result.get(), "format", "command-music-plan");
    cJSON_AddNumberToObject(result.get(), "bytes", output.size());
    return result;
}

Json BuildingFeature::saveMusicLayout(std::string& output) const {
    std::shared_ptr<const building::CommandMusicPlan> plan;
    {
        std::lock_guard lock(mutex);
        plan = musicPlan;
    }
    if (!plan) throw Error("music_unavailable", "尚未载入 MIDI 音乐");
    const std::vector<uint8_t> bytes = formats::writeBdx(building::compileCommandMusicLayout(*plan));
    output.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    Json result = object();
    setString(result.get(), "format", "bdx");
    cJSON_AddNumberToObject(result.get(), "bytes", output.size());
    return result;
}

Json BuildingFeature::loadMusicLayout(Startup& startup) {
    std::shared_ptr<const building::CommandMusicPlan> plan;
    {
        std::lock_guard lock(mutex);
        plan = musicPlan;
    }
    if (!plan) throw Error("music_unavailable", "尚未载入 MIDI 音乐");
    const std::vector<uint8_t> bytes = formats::writeBdx(building::compileCommandMusicLayout(*plan));
    Json args = object();
    setString(args.get(), "format", "bdx");
    setString(args.get(), "name", "命令音乐布局");
    return load(startup, *args, bytes);
}

Json BuildingFeature::startMusic(Startup& startup) {
    std::shared_ptr<const building::CommandMusicPlan> plan;
    {
        std::lock_guard lock(mutex);
        if (!musicPlan) throw Error("music_unavailable", "尚未载入 MIDI 音乐");
        if (commands.busy()) throw Error("building_busy", "建筑施工完成或取消后才能播放命令音乐");
        if (playback.busy()) throw Error("music_busy", "命令音乐已经开始播放");
        plan = musicPlan;
    }
    if (!startup.buildingRpc.ready() || !startup.inventoryPort.native.ready() || !startup.worlds.identityReady())
        throw Error("music_unavailable", "命令音乐需要建筑 RPC、游戏发送器和世界身份入口");
    const uint64_t world = startup.worlds.revision();
    const uint64_t authorization = startup.authentication.resourceGeneration();
    return startup.update.write([this, &startup, plan, world, authorization](void* game) {
        const std::optional<uint64_t> connection = startup.worlds.connectionGeneration(world);
        if (!connection || !startup.worlds.snapshot(game))
            throw Error("music_unavailable", "当前没有可用的游戏连接或玩家");
        Json result{nullptr, cJSON_Delete};
        startup.authentication.publishResources(authorization, [&] {
            startup.worlds.requireRevision(world);
            if (!startup.visibleWorld) throw Error("music_unavailable", "游戏当前已暂停");
            std::lock_guard lock(mutex);
            if (musicPlan != plan) throw Error("music_revision", "命令音乐计划已变化");
            if (commands.busy()) throw Error("building_busy", "建筑施工完成或取消后才能播放命令音乐");
            std::vector<MusicPlayback::Point> points;
            points.reserve(plan->points.size());
            for (const building::CommandMusicPoint& point : plan->points)
                points.push_back({point.tick, point.command});
            // update.write runs after this frame's feature tick; the first playable update is the next one.
            playback.start({world, *connection, authorization}, startup.update.tick() + 1, std::move(points),
                plan->durationTicks);
            result = playbackStatus(playback.status());
        });
        return result;
    }, std::chrono::milliseconds{700});
}

Json BuildingFeature::musicPlayback() const {
    return playbackStatus(playback.status());
}

Json BuildingFeature::stopMusic() {
    playback.cancel();
    return musicPlayback();
}

Json BuildingFeature::clearMusic() {
    {
        std::lock_guard lock(mutex);
        playback.cancel();
        musicPlan.reset();
        musicOutput.reset();
        musicStatus.reset();
    }
    return music();
}

void BuildingFeature::advanceMusic(Startup& startup, void* game) {
    using Transactions = InventoryTransactions;
    constexpr Transactions::Owner owner = Transactions::Owner::CommandMusic;
    if (!playback.busy()) {
        startup.inventoryTransactions.release(owner);
        return;
    }
    const uint64_t world = startup.worlds.revision();
    const std::optional<uint64_t> connection = startup.worlds.connectionGeneration(world);
    const bool authorized = startup.authentication.authorized();
    std::optional<MusicPlayback::Scope> scope;
    if (connection && authorized) scope = {world, *connection, startup.authentication.resourceGeneration()};
    const bool admitted = scope && startup.visibleWorld;
    const uint64_t updateTick = startup.update.tick();
    playback.advance(scope, admitted, updateTick, {});
    if (!playback.busy()) {
        startup.inventoryTransactions.release(owner);
        return;
    }
    assert(scope);
    assert(admitted);
    if (!startup.inventoryPort.selectionAllowed(world) || !startup.inventoryPort.native.hasSender()) return;
    const Transactions::Session session{world, *connection};
    if (!startup.inventoryTransactions.acquire(session, owner)) return;
    const std::optional<WorldSession::Snapshot> identity = startup.worlds.snapshot(game);
    if (!identity) {
        startup.inventoryTransactions.release(owner);
        return;
    }
    playback.advance(scope, admitted, updateTick, [&](std::span<const std::string> batch,
        std::string_view uuid, const std::function<bool(size_t, const std::function<void()>&)>& arm) {
        return startup.buildingRpc.send(identity->player, batch, uuid,
            [&](size_t count, const std::function<void()>& transmit) {
            bool armed = false;
            try {
                startup.authentication.publishResources(scope->authorization, [&] {
                    if (startup.visibleWorld && startup.worlds.revision() == world &&
                        startup.worlds.connectionGeneration(world) == connection && arm(count, transmit))
                        armed = true;
                });
            } catch (const Error& error) {
                if (error.code != "auth_required" && error.code != "auth_capability" && error.code != "auth_changed") throw;
                playback.cancel();
            }
            return armed;
        });
    });
    startup.inventoryTransactions.release(owner);
}

}
