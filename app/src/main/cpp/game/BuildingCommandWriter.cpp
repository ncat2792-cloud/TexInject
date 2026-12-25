#include "BuildingCommandWriter.h"
#include "Startup.h"
#include "platform/net/BuildingRpc.h"
#include <algorithm>
#include <android/log.h>
#include <cctype>
#include <cmath>

namespace infinite::game {
namespace {

constexpr int32_t cellHorizontalSpan = 9;
constexpr int32_t cellVerticalSpan = 4;
constexpr int32_t editorSafeRadius = 6;
constexpr int32_t teleportOffsetY = 2;
constexpr int32_t tickingHaloBlocks = 16;
constexpr size_t maxWritesPerTick = 32;
constexpr std::chrono::milliseconds targetSettle{150};
constexpr std::chrono::seconds targetRetry{4};
constexpr std::chrono::seconds targetTimeout{45};

int32_t floorDiv(int32_t value, int32_t divisor) {
    const int32_t q = value / divisor;
    const int32_t r = value % divisor;
    return (r != 0 && ((r < 0) != (divisor < 0))) ? q - 1 : q;
}

std::string normalizeBlockLeaf(std::string_view raw) {
    const size_t colon = raw.rfind(':');
    if (colon != std::string_view::npos) raw.remove_prefix(colon + 1);
    std::string out;
    out.reserve(raw.size());
    for (unsigned char ch : raw) out.push_back(static_cast<char>(std::tolower(ch)));
    return out;
}

bool isCommandBlockShell(std::string_view blockName) {
    const std::string leaf = normalizeBlockLeaf(blockName);
    return leaf == "command_block" || leaf == "commandblock" || leaf == "control" ||
        leaf == "repeating_command_block" || leaf == "repeatingcommandblock" ||
        leaf == "chain_command_block" || leaf == "chaincommandblock";
}

bool withinSafeRadius(const PlayerEnvironment::Position& pos, const std::array<int32_t, 3>& target) {
    const float dx = pos.point[0] - (static_cast<float>(target[0]) + 0.5f);
    const float dy = pos.feetY - static_cast<float>(target[1]);
    const float dz = pos.point[2] - (static_cast<float>(target[2]) + 0.5f);
    constexpr float maxSq = static_cast<float>(editorSafeRadius * editorSafeRadius);
    return (dx * dx + dy * dy + dz * dz) <= maxSq;
}

std::string tpCommand(const std::array<int32_t, 3>& pos) {
    return "/tp @s " + std::to_string(pos[0]) + ".5 " + std::to_string(pos[1] + teleportOffsetY) +
        " " + std::to_string(pos[2]) + ".5";
}

} // namespace

BuildingCommandWriter::Plan BuildingCommandWriter::buildPlan(
    std::span<const formats::IBuild::CommandBlock> source,
    const building::BlockTransform& transform, std::array<int32_t, 3> origin,
    uint64_t worldRev, uint64_t authorization) {
    Plan plan;
    plan.worldRev = worldRev;
    plan.authorization = authorization;
    plan.records.reserve(source.size());
    const std::array<int32_t, 3> effOrigin = transform.effectiveOrigin(origin);
    for (const formats::IBuild::CommandBlock& cb : source) {
        if (cb.mode > 2) continue;
        const int32_t sx = floorDiv(cb.position[0], 16);
        const int32_t sy = floorDiv(cb.position[1], 16);
        const int32_t sz = floorDiv(cb.position[2], 16);
        const std::array<int32_t, 3> rc = transform.applyCoord({sx, sy, sz});
        const std::array<int32_t, 3> lc = transform.applyLocal(
            {cb.position[0] - sx * 16, cb.position[1] - sy * 16, cb.position[2] - sz * 16});
        NativeCommandBlock::Record rec;
        rec.position = {effOrigin[0] + rc[0] * 16 + lc[0],
                        effOrigin[1] + rc[1] * 16 + lc[1],
                        effOrigin[2] + rc[2] * 16 + lc[2]};
        rec.mode = cb.mode;
        rec.executeFirst = (cb.flags & 1u) != 0u;
        rec.trackOutput = (cb.flags & 2u) != 0u;
        rec.conditional = (cb.flags & 4u) != 0u;
        rec.needRedstone = (cb.flags & 8u) != 0u;
        rec.tickDelay = std::max<int32_t>(0, cb.tickDelay);
        rec.command = cb.command;
        rec.lastOutput = cb.lastOutput;
        rec.name = cb.name;
        rec.filteredName = cb.filteredName;
        plan.records.push_back(std::move(rec));
    }
    std::stable_sort(plan.records.begin(), plan.records.end(),
        [](const NativeCommandBlock::Record& a, const NativeCommandBlock::Record& b) {
            const int32_t acx = floorDiv(a.position[0], cellHorizontalSpan);
            const int32_t bcx = floorDiv(b.position[0], cellHorizontalSpan);
            if (acx != bcx) return acx < bcx;
            const int32_t acz = floorDiv(a.position[2], cellHorizontalSpan);
            const int32_t bcz = floorDiv(b.position[2], cellHorizontalSpan);
            if (acz != bcz) return acz < bcz;
            const int32_t acy = floorDiv(a.position[1], cellVerticalSpan);
            const int32_t bcy = floorDiv(b.position[1], cellVerticalSpan);
            if (acy != bcy) return acy < bcy;
            return a.position < b.position;
        });
    return plan;
}

void BuildingCommandWriter::arm(Plan nextPlan) {
    std::lock_guard lock(mutex);
    plan = std::move(nextPlan);
    cursor = 0;
    mutedFeedback = false;
    addedTickingArea = false;
    arrived = false;
    errorText.clear();
    phase = plan.records.empty() ? Phase::Idle : Phase::Armed;
}

bool BuildingCommandWriter::begin() {
    std::lock_guard lock(mutex);
    if (phase != Phase::Armed || plan.records.empty()) return false;
    cursor = 0;
    arrived = false;
    errorText.clear();
    phase = Phase::PrepareTarget;
    return true;
}

void BuildingCommandWriter::cancel() {
    std::lock_guard lock(mutex);
    phase = Phase::Idle;
    errorText.clear();
    mutedFeedback = false;
    addedTickingArea = false;
}

void BuildingCommandWriter::reset() { cancel(); }

bool BuildingCommandWriter::armed() const {
    std::lock_guard lock(mutex);
    return phase == Phase::Armed;
}

bool BuildingCommandWriter::active() const {
    std::lock_guard lock(mutex);
    return phase != Phase::Idle && phase != Phase::Armed &&
        phase != Phase::Complete && phase != Phase::Failed;
}

BuildingCommandWriter::Status BuildingCommandWriter::status() const {
    std::lock_guard lock(mutex);
    Status out;
    out.active = phase != Phase::Idle && phase != Phase::Armed &&
        phase != Phase::Complete && phase != Phase::Failed;
    out.finished = phase == Phase::Complete;
    out.failed = phase == Phase::Failed;
    out.written = cursor;
    out.total = plan.records.size();
    out.error = errorText;
    if (out.active) {
        out.stageDetail = "正在写入命令方块 " + std::to_string(cursor) + "/" + std::to_string(plan.records.size());
    } else if (out.finished) {
        out.stageDetail = "命令方块写入完成（共 " + std::to_string(plan.records.size()) + " 个）";
    } else if (out.failed) {
        out.stageDetail = errorText.empty() ? "命令方块写入失败" : errorText;
    }
    return out;
}

void BuildingCommandWriter::failLocked(std::string reason) {
    __android_log_print(ANDROID_LOG_WARN, "InfiniteCmdBlock",
        "failed cursor=%zu/%zu reason=%s", cursor, plan.records.size(), reason.c_str());
    errorText = std::move(reason);
    phase = Phase::Failed;
}

bool BuildingCommandWriter::sendControl(Startup& startup, void* player, uint64_t worldRev,
    const std::optional<uint64_t>& connection, std::span<const std::string> batch) {
    if (!startup.inventoryPort.native.hasSender()) return false;
    const std::string uuid = std::string(net::buildingUuidPrefix) + "cmd_" + std::to_string(++commandSeq);
    return startup.buildingRpc.send(player, batch, uuid,
        [&](size_t, const std::function<void()>& transmit) {
            bool sent = false;
            try {
                startup.authentication.publishResources(plan.authorization, [&] {
                    if (!startup.visibleWorld || startup.worlds.revision() != worldRev ||
                        startup.worlds.connectionGeneration(worldRev) != connection) return;
                    transmit();
                    sent = true;
                });
            } catch (const Error& error) {
                if (error.code != "auth_required" && error.code != "auth_capability" && error.code != "auth_changed") throw;
            }
            return sent;
        });
}

void BuildingCommandWriter::tick(Startup& startup, void* game,
    const std::optional<BuildingCommands::Scope>& scope,
    bool admitted, uint64_t worldRev,
    const std::optional<uint64_t>& connection) {
    std::lock_guard lock(mutex);
    if (phase == Phase::Idle || phase == Phase::Armed || phase == Phase::Complete || phase == Phase::Failed) return;
    if (!admitted || !scope || !connection || worldRev != plan.worldRev) {
        failLocked("世界或授权状态变化，已中断命令方块写入");
        return;
    }
    if (!startup.commandBlock.ready() || !startup.inventoryPort.native.ready() ||
        !startup.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial) ||
        !startup.playerEnvironment.ready(PlayerEnvironment::Kind::Blocks)) {
        failLocked("命令方块原生写入入口未就绪");
        return;
    }
    void* client = startup.clients.primary(game);
    const std::optional<WorldSession::Snapshot> identity = startup.worlds.snapshot(game);
    if (!client || !identity) return;
    void* player = identity->player;
    const auto now = std::chrono::steady_clock::now();

    if (cursor >= plan.records.size()) {
        std::vector<std::string> cleanup;
        if (addedTickingArea) cleanup.push_back("/tickingarea remove infinitecz_build");
        if (mutedFeedback) cleanup.push_back("/gamerule sendcommandfeedback true");
        if (!cleanup.empty()) sendControl(startup, player, worldRev, connection, cleanup);
        addedTickingArea = false;
        mutedFeedback = false;
        __android_log_print(ANDROID_LOG_INFO, "InfiniteCmdBlock",
            "completed total=%zu", plan.records.size());
        phase = Phase::Complete;
        return;
    }

    const NativeCommandBlock::Record& nextRec = plan.records[cursor];
    switch (phase) {
    case Phase::PrepareTarget: {
        const PlayerEnvironment::Position pos = startup.playerEnvironment.playerPosition(player);
        const std::optional<std::string> shell = startup.playerEnvironment.readBlockName(
            player, client, {nextRec.position[0], nextRec.position[1], nextRec.position[2]});
        if (withinSafeRadius(pos, nextRec.position) && shell && isCommandBlockShell(*shell)) {
            phase = Phase::WriteBurst;
            return;
        }
        std::vector<std::string> cmds;
        const bool willMute = !mutedFeedback;
        if (willMute) {
            cmds.push_back("/gamerule sendcommandfeedback false");
            cmds.push_back("/gamemode c @s");
        }
        const bool willTickArea = !shell;
        if (willTickArea) {
            const int32_t y = std::clamp(nextRec.position[1], -60, 315);
            if (addedTickingArea) cmds.push_back("/tickingarea remove infinitecz_build");
            cmds.push_back("/tickingarea add " +
                std::to_string(nextRec.position[0] - tickingHaloBlocks) + " " + std::to_string(y) + " " +
                std::to_string(nextRec.position[2] - tickingHaloBlocks) + " " +
                std::to_string(nextRec.position[0] + tickingHaloBlocks) + " " + std::to_string(y) + " " +
                std::to_string(nextRec.position[2] + tickingHaloBlocks) + " infinitecz_build true");
        }
        cmds.push_back(tpCommand(nextRec.position));
        if (!sendControl(startup, player, worldRev, connection, cmds)) return;
        if (willMute) mutedFeedback = true;
        if (willTickArea) addedTickingArea = true;
        arrived = false;
        retryAt = now + targetRetry;
        deadline = now + targetTimeout;
        phase = Phase::WaitTarget;
        return;
    }
    case Phase::WaitTarget: {
        const PlayerEnvironment::Position pos = startup.playerEnvironment.playerPosition(player);
        const bool near = withinSafeRadius(pos, nextRec.position);
        const std::optional<std::string> shell = startup.playerEnvironment.readBlockName(
            player, client, {nextRec.position[0], nextRec.position[1], nextRec.position[2]});
        if (!arrived) {
            if (near && shell && isCommandBlockShell(*shell)) {
                arrived = true;
                settleUntil = now + targetSettle;
            } else if (!near && now >= retryAt && now < deadline) {
                const std::array<std::string, 1> tp{tpCommand(nextRec.position)};
                if (sendControl(startup, player, worldRev, connection, tp)) retryAt = now + targetRetry;
            } else if (now >= deadline) {
                failLocked("等待命令方块区块加载或目标到位超时");
            }
            return;
        }
        if (now >= settleUntil) phase = Phase::WriteBurst;
        return;
    }
    case Phase::WriteBurst: {
        if (!startup.inventoryPort.native.hasSender()) return;
        const PlayerEnvironment::Position pos = startup.playerEnvironment.playerPosition(player);
        size_t sentCount = 0;
        while (cursor < plan.records.size() && sentCount < maxWritesPerTick) {
            const NativeCommandBlock::Record& rec = plan.records[cursor];
            if (!withinSafeRadius(pos, rec.position)) {
                phase = Phase::PrepareTarget;
                return;
            }
            const std::optional<std::string> shell = startup.playerEnvironment.readBlockName(
                player, client, {rec.position[0], rec.position[1], rec.position[2]});
            if (!shell || !isCommandBlockShell(*shell)) {
                phase = Phase::PrepareTarget;
                return;
            }
            const bool ok = startup.commandBlock.send(rec, [&](const std::function<void()>& transmit) {
                bool dispatched = false;
                try {
                    startup.authentication.publishResources(plan.authorization, [&] {
                        if (!startup.visibleWorld || startup.worlds.revision() != worldRev ||
                            startup.worlds.connectionGeneration(worldRev) != connection) return;
                        transmit();
                        dispatched = true;
                    });
                } catch (const Error& error) {
                    if (error.code != "auth_required" && error.code != "auth_capability" && error.code != "auth_changed") throw;
                }
                return dispatched;
            });
            if (!ok) {
                failLocked("发送命令方块更新包失败");
                return;
            }
            ++cursor;
            ++sentCount;
        }
        if (cursor >= plan.records.size()) {
            std::vector<std::string> cleanup;
            if (addedTickingArea) cleanup.push_back("/tickingarea remove infinitecz_build");
            if (mutedFeedback) cleanup.push_back("/gamerule sendcommandfeedback true");
            if (!cleanup.empty()) sendControl(startup, player, worldRev, connection, cleanup);
            addedTickingArea = false;
            mutedFeedback = false;
            __android_log_print(ANDROID_LOG_INFO, "InfiniteCmdBlock",
                "completed total=%zu", plan.records.size());
            phase = Phase::Complete;
        }
        return;
    }
    default:
        return;
    }
}

} // namespace infinite::game
