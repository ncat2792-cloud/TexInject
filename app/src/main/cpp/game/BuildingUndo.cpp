#include "BuildingFeature.h"
#include "Startup.h"
#include "building/CommandFormatter.h"
#include <algorithm>
#include <cassert>

namespace infinite::game {

void BuildingFeature::advanceUndoCapture(Startup& startup, void* game) {
    std::lock_guard lock(mutex);
    if (undoCapture.state != UndoCapture::State::Capturing) return;
    const auto fail = [this](std::string reason) {
        undoCapture.state = UndoCapture::State::Failed;
        undoCapture.error = std::move(reason);
        undoCapture.placements = {};
        undoCapture.plan = {};
        undoCapture.originalArguments = {};
    };
    if (!startup.visibleWorld || !startup.authentication.authorized() ||
        startup.worlds.revision() != undoCapture.world ||
        startup.authentication.resourceGeneration() != undoCapture.authorization) {
        fail("authorization_or_world_unavailable");
        return;
    }
    const std::optional<WorldSession::Snapshot> identity = startup.worlds.snapshot(game);
    if (!identity) {
        fail("player_unavailable");
        return;
    }
    const auto startWithoutUndo = [this, &startup, &fail](std::string reason) {
        const std::optional<uint64_t> connection = startup.worlds.connectionGeneration(undoCapture.world);
        if (!connection) {
            fail("building_unavailable");
            return;
        }
        try {
            eraseUndoPlan();
            undoPlan = UndoPlan{};
            {
                std::lock_guard checkpointLock(checkpointMutex);
                undoError = std::move(reason);
            }
            commands.start({undoCapture.world, *connection, undoCapture.authorization}, std::move(undoCapture.plan),
                undoCapture.rate, BuildingCommands::Clock::now());
            importFeedbackMuted = true;
            pendingImportCleanup = false;
            pendingImportMute = false;
            undoCapture.state = UndoCapture::State::Idle;
            undoCapture.placements = {};
            undoCapture.originalArguments = {};
            undoCapture.plan = {};
        } catch (const Error& error) {
            fail(error.code);
        }
    };
    const size_t end = std::min(undoCapture.offset + 512, undoCapture.total);
    std::vector<PlayerEnvironment::BlockPos> positions;
    positions.reserve(end - undoCapture.offset);
    for (size_t index = undoCapture.offset; index < end; ++index) {
        const auto& point = undoCapture.placements[index].position;
        positions.push_back({point[0], point[1], point[2]});
    }
    Json page(nullptr, cJSON_Delete);
    try {
        page = startup.playerEnvironment.worldBlockBatch(identity->player, startup.clients.primary(game), positions,
            startup.blockStates, startup.blockEntities);
    } catch (const Error& error) {
        startWithoutUndo("无法读取目标原方块(" + error.code + ")，已跳过撤销快照");
        return;
    }
    const cJSON* blocks = cJSON_GetObjectItemCaseSensitive(page.get(), "blocks");
    const cJSON* visitedField = cJSON_GetObjectItemCaseSensitive(page.get(), "visited");
    assert(cJSON_IsArray(blocks) && cJSON_IsNumber(visitedField));
    const size_t visited = static_cast<size_t>(visitedField->valuedouble);
    assert(visited > 0 && visited <= positions.size());
    assert(static_cast<size_t>(cJSON_GetArraySize(blocks)) == visited);
    for (size_t index = 0; index < visited; ++index) {
        const cJSON* block = cJSON_GetArrayItem(blocks, static_cast<int>(index));
        if (cJSON_IsNull(block)) {
            startWithoutUndo("目标区域含未加载区块，已跳过撤销快照");
            return;
        }
        const cJSON* entity = cJSON_GetObjectItemCaseSensitive(block, "blockEntity");
        const cJSON* entityError = cJSON_GetObjectItemCaseSensitive(block, "blockEntityError");
        if (cJSON_IsObject(entity) || cJSON_IsString(entityError) || !cJSON_IsNull(entity)) {
            startWithoutUndo("目标区域含方块实体，已跳过撤销快照");
            return;
        }
        const cJSON* states = cJSON_GetObjectItemCaseSensitive(block, "states");
        if (!cJSON_IsObject(states)) {
            startWithoutUndo("原方块状态不可用，已跳过撤销快照");
            return;
        }
        try {
            undoCapture.originalArguments.push_back(building::observedBlockArgument(stringField(block, "id"), states));
        } catch (const Error&) {
            startWithoutUndo("原方块状态无法序列化，已跳过撤销快照");
            return;
        }
    }
    undoCapture.offset += visited;
    if (undoCapture.offset != undoCapture.total) return;
    try {
        std::vector<std::string> undo = building::undoCommands(undoCapture.placements, undoCapture.originalArguments);
        const std::optional<uint64_t> connection = startup.worlds.connectionGeneration(undoCapture.world);
        if (!connection) throw Error("building_unavailable", "施工连接已失效");
        commands.start({undoCapture.world, *connection, undoCapture.authorization}, std::move(undoCapture.plan),
            undoCapture.rate, BuildingCommands::Clock::now());
        importFeedbackMuted = true;
        pendingImportCleanup = false;
        pendingImportMute = false;
        undoPlan = {true, undoCapture.world, undoCapture.worldId, std::move(undo)};
        undoCapture.state = UndoCapture::State::Idle;
        undoCapture.placements = {};
        undoCapture.originalArguments = {};
        undoCapture.plan = {};
        persistUndoPlan();
    } catch (const Error& error) {
        fail(error.code);
    }
}

Json BuildingFeature::undoExecution(Startup& startup) {
    if (playback.busy()) throw Error("building_busy", "命令音乐播放期间不能撤销施工");
    const uint64_t world = startup.worlds.revision();
    const uint64_t authorization = startup.authentication.resourceGeneration();
    if (!startup.buildingRpc.ready() || !startup.inventoryPort.native.ready() || !startup.worlds.identityReady())
        throw Error("building_unavailable", "撤销施工需要 RPC、游戏发送器和世界身份入口");
    {
        std::lock_guard lock(mutex);
        if (undoCapture.state == UndoCapture::State::Capturing || commands.busy())
            throw Error("building_busy", "已有建筑操作正在执行");
    }
    return startup.update.write([this, &startup, world, authorization](void* game) {
        const std::optional<uint64_t> connection = startup.worlds.connectionGeneration(world);
        const std::optional<WorldSession::Snapshot> identity = startup.worlds.snapshot(game);
        if (!connection || !identity)
            throw Error("building_unavailable", "当前没有可用的游戏连接或玩家");
        ensureUndoLoaded();
        bool undoReady = false;
        {
            std::lock_guard lock(mutex);
            undoReady = undoPlan.ready;
        }
        std::string undoFailure;
        {
            std::lock_guard lock(checkpointMutex);
            undoFailure = undoError;
        }
        if (!undoReady && !undoFailure.empty())
            throw Error("building_undo_invalid", undoFailure);
        startup.authentication.publishResources(authorization, [&] {
            startup.worlds.requireRevision(world);
            if (!startup.visibleWorld) throw Error("building_unavailable", "游戏当前已暂停");
            std::lock_guard lock(mutex);
            if (playback.busy() || commands.busy() || !undoPlan.ready || undoPlan.worldId != identity->worldId)
                throw Error("building_busy", "施工撤销计划不属于当前世界");
            executionRevision = revision;
            eraseResumeCheckpoint();
            try {
                commands.start({world, *connection, authorization}, std::move(undoPlan.commands),
                    static_cast<uint32_t>(settings.blocksPerSecond), BuildingCommands::Clock::now());
            } catch (const Error&) {
                undoPlan.ready = false;
                undoPlan.commands = {};
                throw;
            }
            undoPlan.ready = false;
            undoPlan.commands = {};
            undoPlan.worldId.clear();
            eraseUndoPlan();
            executionKind = "undo";
        });
        return execution();
    }, std::chrono::milliseconds{700});
}

void BuildingFeature::ensureCheckpointLoaded() {
    std::lock_guard ioLock(checkpointIoMutex);
    std::lock_guard lock(checkpointMutex);
    if (checkpointLoaded) return;
    try {
        std::optional<BuildingCommands::Checkpoint> saved = executionStore.load();
        if (saved) {
            commands.restore(std::move(*saved));
            checkpointPersisted = true;
        }
        checkpointError.clear();
    } catch (const Error& error) {
        checkpointPersisted = false;
        checkpointError = error.code + ": " + error.what();
    }
    checkpointLoaded = true;
}

void BuildingFeature::checkpointWriterMain() {
    for (;;) {
        std::optional<BuildingCommands::Checkpoint> checkpoint;
        std::optional<BuildingUndoRecord> undo;
        uint64_t generation = 0;
        bool undoTask = false;
        {
            std::unique_lock lock(checkpointMutex);
            checkpointWake.wait(lock, [this] { return checkpointStopping || checkpointPending || undoPending; });
            if (checkpointPending) {
                checkpoint = std::move(*checkpointPending);
                checkpointPending.reset();
                generation = checkpointGeneration;
            } else if (undoPending) {
                undo = std::move(*undoPending);
                undoPending.reset();
                generation = undoGeneration;
                undoTask = true;
            } else {
                return;
            }
        }
        std::lock_guard ioLock(checkpointIoMutex);
        bool current = false;
        {
            std::lock_guard lock(checkpointMutex);
            current = undoTask ? generation == undoGeneration : generation == checkpointGeneration;
        }
        if (!current) continue;
        try {
            if (undoTask) {
                undoStore.save(*undo);
                std::lock_guard lock(checkpointMutex);
                if (generation == undoGeneration) {
                    undoPersisted = true;
                    undoError.clear();
                }
            } else {
                executionStore.save(*checkpoint);
                std::lock_guard lock(checkpointMutex);
                if (generation == checkpointGeneration) {
                    checkpointPersisted = true;
                    checkpointError.clear();
                }
            }
        } catch (const Error& error) {
            std::lock_guard lock(checkpointMutex);
            if (undoTask && generation == undoGeneration) {
                undoPersisted = false;
                undoError = error.code + ": " + error.what();
            } else if (!undoTask && generation == checkpointGeneration) {
                checkpointPersisted = false;
                checkpointError = error.code + ": " + error.what();
            }
        }
    }
}

void BuildingFeature::persistResumeCheckpoint() {
    {
        std::lock_guard lock(mutex);
        if (streamingBuild.active) return;
    }
    const std::optional<BuildingCommands::Checkpoint> checkpoint = commands.checkpoint();
    if (!checkpoint) return;
    {
        std::lock_guard lock(checkpointMutex);
        checkpointPending = checkpoint;
        checkpointLoaded = true;
        checkpointPersisted = false;
        ++checkpointGeneration;
    }
    checkpointWake.notify_one();
}

void BuildingFeature::discardResumeCheckpoint() {
    try {
        eraseResumeCheckpoint();
    } catch (const Error& error) {
        std::lock_guard lock(checkpointMutex);
        checkpointPersisted = false;
        checkpointError = error.code + ": " + error.what();
    }
}

void BuildingFeature::eraseResumeCheckpoint() {
    std::lock_guard ioLock(checkpointIoMutex);
    uint64_t generation = 0;
    {
        std::lock_guard lock(checkpointMutex);
        checkpointPending.reset();
        checkpointLoaded = true;
        checkpointPersisted = false;
        ++checkpointGeneration;
        generation = checkpointGeneration;
    }
    try {
        executionStore.remove();
    } catch (const Error& error) {
        std::lock_guard lock(checkpointMutex);
        if (generation == checkpointGeneration) {
            checkpointPersisted = false;
            checkpointError = error.code + ": " + error.what();
        }
        throw;
    }
    std::lock_guard lock(checkpointMutex);
    if (generation == checkpointGeneration) {
        checkpointPersisted = false;
        checkpointError.clear();
    }
}

void BuildingFeature::ensureUndoLoaded() {
    std::lock_guard featureLock(mutex);
    std::lock_guard ioLock(checkpointIoMutex);
    std::lock_guard lock(checkpointMutex);
    if (undoLoaded) return;
    try {
        std::optional<BuildingUndoRecord> saved = undoStore.load();
        if (saved) {
            undoPersisted = true;
            undoPlan.ready = true;
            undoPlan.world = 0;
            undoPlan.worldId = std::move(saved->worldId);
            undoPlan.commands = std::move(saved->commands);
        }
        undoError.clear();
    } catch (const Error& error) {
        undoError = error.code + ": " + error.what();
    }
    undoLoaded = true;
}

void BuildingFeature::persistUndoPlan() {
    assert(undoPlan.ready);
    BuildingUndoRecord record{undoPlan.worldId, undoPlan.commands};
    {
        std::lock_guard lock(checkpointMutex);
        undoPending = std::move(record);
        undoLoaded = true;
        ++undoGeneration;
    }
    checkpointWake.notify_one();
}

void BuildingFeature::eraseUndoPlan() {
    std::lock_guard ioLock(checkpointIoMutex);
    {
        std::lock_guard lock(checkpointMutex);
        undoPending.reset();
        undoLoaded = true;
        ++undoGeneration;
    }
    undoStore.remove();
    std::lock_guard lock(checkpointMutex);
    undoPersisted = false;
    undoError.clear();
}

bool BuildingFeature::sendImportControl(Startup& startup, void* game,
    const std::optional<BuildingCommands::Scope>& scope, bool admitted, uint64_t worldRev,
    const std::optional<uint64_t>& connection, std::span<const std::string> batch) {
    if (!admitted || !startup.inventoryPort.native.hasSender()) return false;
    const std::optional<WorldSession::Snapshot> identity = startup.worlds.snapshot(game);
    if (!identity) return false;
    uint64_t seq = 0;
    {
        std::lock_guard lock(mutex);
        seq = ++controlCommandSequence;
    }
    const std::string uuid = std::string(net::buildingUuidPrefix) + "ctrl_" + std::to_string(seq);
    return startup.buildingRpc.send(identity->player, batch, uuid,
        [&](size_t, const std::function<void()>& transmit) {
            bool sent = false;
            try {
                startup.authentication.publishResources(scope->authorization, [&] {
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

Json BuildingFeature::cancelExecution() {
    std::future<std::vector<std::string>> pendingPrefetch;
    {
        std::lock_guard lock(mutex);
        pendingPrefetch = std::move(streamingBuild.prefetched);
        clearStreamingBuildLocked();
        if (importFeedbackMuted) {
            importFeedbackMuted = false;
            pendingImportCleanup = true;
            pendingImportMute = false;
        }
        if (undoCapture.state == UndoCapture::State::Capturing) {
            undoCapture.state = UndoCapture::State::Cancelled;
            undoCapture.error = "building_cancelled";
            undoCapture.placements = {};
            undoCapture.plan = {};
            undoCapture.originalArguments = {};
        }
    }
    if (pendingPrefetch.valid()) pendingPrefetch.wait();
    commandWriter.cancel();
    mapMaker.cancel();
    commands.cancel();
    persistResumeCheckpoint();
    return execution();
}

}

