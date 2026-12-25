#include "BuildingFeature.h"
#include "Startup.h"
#include "building/BlockTransform.h"
#include "building/CommandFormatter.h"
#include "platform/crypto/Crypto.h"
#include <cassert>
#include <cmath>

namespace infinite::game {
namespace {
constexpr int32_t horizontalLimit = 30000000;
constexpr int32_t verticalLimit = 4096;
constexpr uint64_t maxUndoCaptureBlocks = 16384;
constexpr uint64_t operationSeedBit = uint64_t{1} << 62;
constexpr uint64_t operationSeedMask = operationSeedBit - 1;

uint64_t operationSeed() {
    const std::string bytes = crypto::random(8);
    uint64_t value = 0;
    for (size_t index = 0; index < bytes.size(); ++index)
        value |= static_cast<uint64_t>(static_cast<unsigned char>(bytes[index])) << (index * 8);
    return (value & operationSeedMask) | operationSeedBit;
}

building::Document::Position buildOrigin(const cJSON& arguments) {
    const std::array<const char*, 3> keys{"x", "y", "z"};
    const std::array<int32_t, 3> limits{horizontalLimit, verticalLimit, horizontalLimit};
    building::Document::Position result;
    for (size_t axis = 0; axis < result.size(); ++axis) {
        const int64_t value = integerField(&arguments, keys[axis]);
        if (value < -limits[axis] || value > limits[axis])
            throw Error("building_coordinate", "建筑目标坐标超出游戏范围");
        result[axis] = static_cast<int32_t>(value);
    }
    return result;
}

} // namespace

BuildingFeature::BuildingFeature(std::filesystem::path checkpointPath)
    : spoolDir(checkpointPath.parent_path() / "building-spool"),
      undoStore(checkpointPath.parent_path() / "building-undo.bin"),
      executionStore(std::move(checkpointPath)), commands(operationSeed()) {
    cleanupStaleSpools();
    checkpointWriter = std::thread([this] { checkpointWriterMain(); });
}

BuildingFeature::~BuildingFeature() {
    std::future<std::vector<std::string>> pendingPrefetch;
    {
        std::lock_guard lock(mutex);
        pendingPrefetch = std::move(streamingBuild.prefetched);
        clearStreamingBuildLocked();
    }
    if (pendingPrefetch.valid()) pendingPrefetch.wait();
    {
        std::lock_guard lock(checkpointMutex);
        checkpointStopping = true;
    }
    checkpointWake.notify_all();
    checkpointWriter.join();
}

void BuildingFeature::clearStreamingBuildLocked() {
    streamingBuild.active = false;
    streamingBuild.lastFinished = false;
    streamingBuild.lastTotalBlocks = 0;
    streamingBuild.lastRegionCount = 0;
    streamingBuild.plan.reset();
    streamingBuild.currentRegion = 0;
    streamingBuild.completedBlocks = 0;
    streamingBuild.currentRegionBlocks = 0;
    streamingBuild.prefetchedRegion = SIZE_MAX;
}

Json BuildingFeature::execution() {
    ensureCheckpointLoaded();
    ensureUndoLoaded();
    const auto makeShort = [&](const char* state, const std::string& kind, const std::string& name,
        const std::string& detail, double done, double total, uint32_t rate, const std::string& err) {
        Json result = object();
        setString(result.get(), "state", state); setString(result.get(), "kind", kind);
        setString(result.get(), "operation", "0"); setString(result.get(), "fileName", name);
        setString(result.get(), "stageDetail", detail);
        cJSON_AddNumberToObject(result.get(), "confirmed", done); cJSON_AddNumberToObject(result.get(), "total", total);
        cJSON_AddNumberToObject(result.get(), "blocksPerSecond", rate);
        cJSON_AddBoolToObject(result.get(), "cancelling", false); cJSON_AddBoolToObject(result.get(), "resumable", false);
        cJSON_AddBoolToObject(result.get(), "persistedResume", false); setString(result.get(), "resumeError", "");
        std::lock_guard checkpointLock(checkpointMutex);
        cJSON_AddBoolToObject(result.get(), "undoReady", undoPlan.ready);
        cJSON_AddBoolToObject(result.get(), "undoPersisted", undoPlan.ready && undoPersisted);
        setString(result.get(), "undoError", undoError); setString(result.get(), "error", err);
        return result;
    };
    {
        std::lock_guard lock(mutex);
        if (parsing) return makeShort("parsing", executionKind, parsingFileName, "正在读取建筑", 0, 0, settings.blocksPerSecond, "");
        const std::string activeName = (blueprint && !blueprint->name().empty()) ? blueprint->name() : loadedName;
        if (undoCapture.state != UndoCapture::State::Idle) {
            const char* state = undoCapture.state == UndoCapture::State::Capturing ? "capturing" :
                undoCapture.state == UndoCapture::State::Failed ? "failed" : "cancelled";
            return makeShort(state, "build", activeName, "正在采集撤销快照", static_cast<double>(undoCapture.offset),
                static_cast<double>(undoCapture.total), undoCapture.rate, undoCapture.error);
        }
        const BuildingCommandWriter::Status cmdW = commandWriter.status();
        const BuildingMapMaker::Status mapSt = mapMaker.status();
        if (cmdW.active || cmdW.failed || (cmdW.finished && !mapSt.active && !mapSt.failed && !mapSt.finished)) {
            const char* st = cmdW.active ? "running" : cmdW.failed ? "failed" : "completed";
            const double blockTotal = static_cast<double>(lastImportTotalBlocks);
            return makeShort(st, "build", activeName, cmdW.stageDetail, blockTotal, blockTotal,
                settings.blocksPerSecond, cmdW.error);
        }
        if (mapSt.active || mapSt.failed || mapSt.finished) {
            const char* st = mapSt.active ? "running" : mapSt.failed ? "failed" : "completed";
            const double blockTotal = static_cast<double>(lastImportTotalBlocks);
            Json result = makeShort(st, "build", activeName, mapSt.stageDetail, blockTotal, blockTotal,
                settings.blocksPerSecond, mapSt.error);
            cJSON_AddNumberToObject(result.get(), "mapCompleted", static_cast<double>(mapSt.completedTiles));
            cJSON_AddNumberToObject(result.get(), "mapTotal", static_cast<double>(mapSt.totalTiles));
            return result;
        }
    }
    const BuildingCommands::Status status = commands.status();
    Json result = object();
    uint64_t confirmed = status.confirmed;
    uint64_t total = status.total;
    size_t regionIndex = 0, regionCount = 0;
    bool streamActive = false;
    std::string activeName;
    {
        std::lock_guard featureLock(mutex);
        activeName = (blueprint && !blueprint->name().empty()) ? blueprint->name() : loadedName;
        if (streamingBuild.active && streamingBuild.plan != nullptr) {
            streamActive = true;
            const uint64_t regionDone = status.total > 0
                ? (streamingBuild.currentRegionBlocks * status.confirmed) / status.total : 0ULL;
            confirmed = streamingBuild.completedBlocks + regionDone;
            total = streamingBuild.plan->totalBlocks();
            regionIndex = streamingBuild.currentRegion + 1;
            regionCount = streamingBuild.plan->regionCount();
        } else if (streamingBuild.lastFinished && status.state == BuildingCommands::State::Complete) {
            confirmed = streamingBuild.lastTotalBlocks;
            total = streamingBuild.lastTotalBlocks;
            regionIndex = streamingBuild.lastRegionCount;
            regionCount = streamingBuild.lastRegionCount;
        } else if (lastImportTotalBlocks > 0 && status.total > 0 && executionKind == "build") {
            confirmed = status.state == BuildingCommands::State::Complete
                ? lastImportTotalBlocks : (lastImportTotalBlocks * status.confirmed) / status.total;
            total = lastImportTotalBlocks;
        }
        cJSON_AddBoolToObject(result.get(), "undoReady", undoPlan.ready);
        std::lock_guard checkpointLock(checkpointMutex);
        cJSON_AddBoolToObject(result.get(), "persistedResume", !streamActive && status.resumable && checkpointPersisted);
        setString(result.get(), "resumeError", checkpointError);
        cJSON_AddBoolToObject(result.get(), "undoPersisted", undoPlan.ready && undoPersisted);
        setString(result.get(), "undoError", undoError);
    }
    const char* stateStr = (streamActive && status.state == BuildingCommands::State::Complete)
        ? "running" : BuildingCommands::name(status.state);
    std::string stageDetail = "准备就绪";
    if (std::string_view(stateStr) == "running" || std::string_view(stateStr) == "waiting") {
        const char* actionText = commands.waitingForChunks()
            ? "正在等待传送与区块加载" : "正在执行方块指令（/fill）";
        stageDetail = regionCount > 0
            ? ("区域 " + std::to_string(regionIndex) + "/" + std::to_string(regionCount) + " · " + actionText)
            : actionText;
    } else if (std::string_view(stateStr) == "completed") {
        stageDetail = "任务已完成";
    } else if (std::string_view(stateStr) == "failed") {
        stageDetail = status.error.empty() ? "任务失败" : status.error;
    } else if (std::string_view(stateStr) == "cancelled") {
        stageDetail = "任务已取消";
    }
    setString(result.get(), "state", stateStr);
    setString(result.get(), "operation", std::to_string(status.operation));
    setString(result.get(), "fileName", activeName);
    setString(result.get(), "stageDetail", stageDetail);
    cJSON_AddNumberToObject(result.get(), "confirmed", static_cast<double>(confirmed));
    cJSON_AddNumberToObject(result.get(), "total", static_cast<double>(total));
    cJSON_AddNumberToObject(result.get(), "blocksPerSecond", status.blocksPerSecond);
    if (regionCount > 0) {
        cJSON_AddNumberToObject(result.get(), "regionIndex", static_cast<double>(regionIndex));
        cJSON_AddNumberToObject(result.get(), "regionCount", static_cast<double>(regionCount));
    }
    cJSON_AddBoolToObject(result.get(), "cancelling", status.cancelling);
    cJSON_AddBoolToObject(result.get(), "resumable", !streamActive && status.resumable);
    setString(result.get(), "error", status.error);
    setString(result.get(), "kind", executionKind);
    return result;
}

Json BuildingFeature::build(Startup& startup, const cJSON& arguments) {
    if (playback.busy()) throw Error("building_busy", "命令音乐播放期间不能开始建筑施工");
    const std::string expected = stringField(&arguments, "revision");
    const std::string anchor = stringField(&arguments, "anchor");
    std::optional<int64_t> requestedRate;
    if (cJSON_HasObjectItem(&arguments, "blocksPerSecond")) {
        requestedRate = integerField(&arguments, "blocksPerSecond");
        if (*requestedRate < building::ProjectionSettings::minimumBlocksPerSecond ||
            *requestedRate > building::ProjectionSettings::maximumBlocksPerSecond)
            throw Error("building_command_argument", "施工速度需要 1..200000 方块/秒");
    }
    std::optional<int> reqRotX, reqRotY;
    if (cJSON_HasObjectItem(&arguments, "rotateX")) {
        const int64_t angle = integerField(&arguments, "rotateX");
        if (!building::BlockTransform::validAngle(static_cast<int>(angle)))
            throw Error("building_command_argument", "rotateX 仅支持 0/90/180/270");
        reqRotX = static_cast<int>(angle);
    }
    if (cJSON_HasObjectItem(&arguments, "rotateY")) {
        const int64_t angle = integerField(&arguments, "rotateY");
        if (!building::BlockTransform::validAngle(static_cast<int>(angle)))
            throw Error("building_command_argument", "rotateY 仅支持 0/90/180/270");
        reqRotY = static_cast<int>(angle);
    }
    if (anchor != "player" && anchor != "coordinates")
        throw Error("building_command_argument", "未知施工定位方式");
    std::shared_ptr<const building::ChunkedBlueprint> source;
    int64_t rate;
    int rotX = 0, rotY = 0;
    {
        std::lock_guard lock(mutex);
        if (!blueprint || expected != std::to_string(revision)) throw Error("building_revision", "建筑文件已变化");
        source = blueprint;
        rate = requestedRate ? *requestedRate : settings.blocksPerSecond;
        rotX = reqRotX ? *reqRotX : settings.rotateX;
        rotY = reqRotY ? *reqRotY : settings.rotateY;
    }
    const uint64_t worldRev = startup.worlds.revision();
    const uint64_t authorization = startup.authentication.resourceGeneration();
    if (!startup.buildingRpc.ready() || !startup.inventoryPort.native.ready() || !startup.worlds.identityReady() ||
        !startup.clients.ready() || !startup.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial))
        throw Error("building_unavailable", "建筑施工需要 RPC、发送器、世界及玩家位置入口");

    const std::array<const char*, 3> positionKeys{"x", "y", "z"};
    const Json player = startup.update.read([&startup, worldRev, positionKeys](void* game) {
        startup.worlds.requireRevision(worldRev);
        if (!startup.visibleWorld || !startup.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial))
            throw Error("building_unavailable", "当前无法读取玩家施工坐标");
        const std::optional<WorldSession::Snapshot> snapshot = startup.worlds.snapshot(game);
        if (!snapshot) throw Error("player_unavailable", "当前没有玩家");
        const PlayerEnvironment::Position pos = startup.playerEnvironment.playerPosition(snapshot->player);
        const std::array<double, 3> values{pos.point[0], pos.feetY, pos.point[2]};
        Json result = object();
        const std::array<int32_t, 3> limits{horizontalLimit, verticalLimit, horizontalLimit};
        for (size_t axis = 0; axis < values.size(); ++axis) {
            if (!std::isfinite(values[axis]) || values[axis] < -limits[axis] || values[axis] > limits[axis])
                throw Error("building_coordinate", "玩家施工坐标超出游戏范围");
            cJSON_AddNumberToObject(result.get(), positionKeys[axis], std::floor(values[axis]));
        }
        return result;
    }, std::chrono::milliseconds{700});
    building::Document::Position playerOrigin{};
    for (size_t axis = 0; axis < playerOrigin.size(); ++axis)
        playerOrigin[axis] = static_cast<int32_t>(integerField(player.get(), positionKeys[axis]));
    const bool autoMaps = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(&arguments, "autoMaps"));
    const building::BlockTransform xform(rotX, rotY, source->minimum(), source->maximum());
    const std::array<int32_t, 3> minimum = xform.anchoredMin(), maximum = xform.anchoredMax();
    building::Document::Position targetOrigin = anchor == "coordinates" ? buildOrigin(arguments) : playerOrigin;
    if (autoMaps) targetOrigin = BuildingMapMaker::alignOriginToMapGrid(targetOrigin, minimum);
    std::array<int32_t, 3> worldMin{}, worldMax{};
    for (size_t axis = 0; axis < targetOrigin.size(); ++axis) {
        const int32_t limit = axis == 1 ? verticalLimit : horizontalLimit;
        const int64_t low = int64_t{targetOrigin[axis]} + minimum[axis];
        const int64_t high = int64_t{targetOrigin[axis]} + maximum[axis];
        if (low < -limit || high > limit) throw Error("building_coordinate", "建筑边界超出游戏范围");
        worldMin[axis] = static_cast<int32_t>(low); worldMax[axis] = static_cast<int32_t>(high);
    }
    const std::optional<BuildingMapMaker::Plan> mapPlan = autoMaps
        ? std::optional<BuildingMapMaker::Plan>(BuildingMapMaker::buildPlan(worldMin, worldMax, worldRev, authorization))
        : std::nullopt;
    const std::optional<BuildingCommandWriter::Plan> cmdPlan = !source->commandBlocks().empty()
        ? std::optional<BuildingCommandWriter::Plan>(BuildingCommandWriter::buildPlan(
            source->commandBlocks(), xform, targetOrigin, worldRev, authorization))
        : std::nullopt;

    auto streamPlan = std::make_shared<building::StreamingImport>(source, targetOrigin, playerOrigin, rotX, rotY);
    if (streamPlan->regionCount() == 0) throw Error("building_empty", "建筑内没有可施工的方块");
    const bool captureUndo = streamPlan->totalBlocks() <= maxUndoCaptureBlocks &&
        startup.blockStates.ready() && startup.blockEntities.ready();

    std::vector<building::Placement> placements;
    std::vector<std::string> firstBatch;
    if (captureUndo) {
        placements = streamPlan->collectAllPlacements();
        for (size_t r = 0; r < streamPlan->regionCount(); ++r) {
            std::vector<std::string> reg = streamPlan->compileRegion(r);
            firstBatch.insert(firstBatch.end(), std::make_move_iterator(reg.begin()), std::make_move_iterator(reg.end()));
        }
    } else {
        firstBatch = streamPlan->compileRegion(0);
    }

    return startup.update.write([this, &startup, expected, source, worldRev, authorization,
        streamPlan, firstBatch = std::move(firstBatch), placements = std::move(placements),
        rate, captureUndo, mapPlan = std::move(mapPlan), cmdPlan = std::move(cmdPlan)](void* game) mutable {
        const std::optional<uint64_t> connection = startup.worlds.connectionGeneration(worldRev);
        const std::optional<WorldSession::Snapshot> identity = startup.worlds.snapshot(game);
        if (!connection || !identity)
            throw Error("building_unavailable", "当前没有可用的游戏连接或玩家");
        startup.authentication.publishResources(authorization, [&] {
            startup.worlds.requireRevision(worldRev);
            if (!startup.visibleWorld) throw Error("building_unavailable", "游戏当前已暂停");
            std::lock_guard lock(mutex);
            if (blueprint != source || expected != std::to_string(revision))
                throw Error("building_revision", "建筑文件已变化");
            if (playback.busy() || commands.busy() || streamingBuild.active || commandWriter.active() || mapMaker.active() ||
                undoCapture.state == UndoCapture::State::Capturing)
                throw Error("building_busy", "已有建筑操作正在执行");
            eraseResumeCheckpoint();
            undoCapture = UndoCapture{};
            clearStreamingBuildLocked();
            lastImportTotalBlocks = streamPlan->totalBlocks();
            if (cmdPlan) commandWriter.arm(std::move(*cmdPlan)); else commandWriter.reset();
            if (mapPlan) mapMaker.arm(std::move(*mapPlan)); else mapMaker.reset();
            executionRevision = revision;
            executionKind = "build";
            if (!captureUndo) {
                eraseUndoPlan();
                undoPlan = UndoPlan{};
                {
                    std::lock_guard checkpointLock(checkpointMutex);
                    undoError = "分块流式施工已跳过逐格撤销快照";
                }
                const BuildingCommands::Scope scope{worldRev, *connection, authorization};
                streamingBuild.active = true;
                streamingBuild.scope = scope;
                streamingBuild.plan = streamPlan;
                streamingBuild.currentRegion = 0;
                streamingBuild.completedBlocks = 0;
                streamingBuild.currentRegionBlocks = streamPlan->region(0).blockCount;
                streamingBuild.rate = static_cast<uint32_t>(rate);
                if (streamPlan->regionCount() > 1) {
                    streamingBuild.prefetched = std::async(std::launch::async,
                        [streamPlan] { return streamPlan->compileRegion(1); });
                    streamingBuild.prefetchedRegion = 1;
                }
                commands.start(scope, std::move(firstBatch), static_cast<uint32_t>(rate), BuildingCommands::Clock::now());
                importFeedbackMuted = true;
                pendingImportCleanup = false;
                pendingImportMute = false;
                return;
            }
            undoCapture.state = UndoCapture::State::Capturing;
            undoCapture.world = worldRev;
            undoCapture.authorization = authorization;
            undoCapture.worldId = identity->worldId;
            undoCapture.rate = static_cast<uint32_t>(rate);
            undoCapture.total = placements.size();
            undoCapture.placements = std::move(placements);
            undoCapture.plan = std::move(firstBatch);
        });
        return execution();
    }, std::chrono::milliseconds{700});
}

Json BuildingFeature::resumeExecution(Startup& startup) {
    ensureCheckpointLoaded();
    std::string resumeFailure;
    {
        std::lock_guard lock(checkpointMutex);
        resumeFailure = checkpointError;
    }
    if (!commands.status().resumable && !resumeFailure.empty())
        throw Error("building_resume_invalid", resumeFailure);
    if (playback.busy()) throw Error("building_busy", "命令音乐播放期间不能恢复建筑施工");
    const uint64_t worldRev = startup.worlds.revision();
    const uint64_t authorization = startup.authentication.resourceGeneration();
    if (!startup.buildingRpc.ready() || !startup.inventoryPort.native.ready() || !startup.worlds.identityReady())
        throw Error("building_unavailable", "恢复施工需要 RPC、游戏发送器和世界身份入口");
    const uint32_t rate = commands.status().blocksPerSecond;
    return startup.update.write([this, &startup, worldRev, authorization, rate](void* game) {
        const std::optional<uint64_t> connection = startup.worlds.connectionGeneration(worldRev);
        if (!connection || !startup.worlds.snapshot(game))
            throw Error("building_unavailable", "当前没有可用的游戏连接或玩家");
        startup.authentication.publishResources(authorization, [&] {
            startup.worlds.requireRevision(worldRev);
            if (!startup.visibleWorld) throw Error("building_unavailable", "游戏当前已暂停");
            std::lock_guard lock(mutex);
            if (blueprint && executionRevision != revision)
                throw Error("building_revision", "原施工文档已变化，不能恢复旧游标");
            if (playback.busy()) throw Error("building_busy", "命令音乐播放期间不能恢复建筑施工");
            commands.resume({worldRev, *connection, authorization}, rate, BuildingCommands::Clock::now());
            try {
                eraseResumeCheckpoint();
            } catch (const Error&) {
                commands.cancel();
                persistResumeCheckpoint();
                throw;
            }
            executionKind = "build";
            importFeedbackMuted = true;
            pendingImportCleanup = false;
            pendingImportMute = true;
        });
        return execution();
    }, std::chrono::milliseconds{700});
}

void BuildingFeature::receive(BuildingCommands::Scope scope, std::string_view body) {
    if (!commands.busy()) return;
    try {
        const std::optional<net::BuildingReply> reply = net::readBuildingReply(body);
        if (reply) commands.receive(scope, *reply);
    } catch (const Error& error) {
        if (error.code != "building_rpc_wire") throw;
        commands.invalidReply(scope);
    }
    persistResumeCheckpoint();
}

void BuildingFeature::advanceIdleExecution(Startup& startup, void* game,
    const std::optional<BuildingCommands::Scope>& scope, bool admitted, uint64_t worldRev,
    const std::optional<uint64_t>& connection) {
    bool runCleanup = false;
    std::shared_ptr<const building::StreamingImport> plan;
    std::future<std::vector<std::string>> prefetched;
    size_t nextIdx = SIZE_MAX;
    uint32_t rate = 20;
    {
        std::lock_guard lock(mutex);
        const BuildingCommands::Status cmdSt = commands.status();
        const bool streamRunning = streamingBuild.active && streamingBuild.plan != nullptr;
        if (!streamRunning) {
            if (cmdSt.state == BuildingCommands::State::Complete && admitted) {
                if (commandWriter.armed()) commandWriter.begin();
                else if (!commandWriter.active() && mapMaker.armed()) mapMaker.begin();
            }
            if (importFeedbackMuted && !commandWriter.active() && !mapMaker.active()) {
                importFeedbackMuted = false;
                if (cmdSt.state != BuildingCommands::State::Complete) pendingImportCleanup = true;
            }
            runCleanup = pendingImportCleanup;
        } else if (cmdSt.state != BuildingCommands::State::Complete || !admitted) {
            prefetched = std::move(streamingBuild.prefetched);
            clearStreamingBuildLocked();
            commandWriter.cancel();
            mapMaker.cancel(&startup);
            if (importFeedbackMuted) {
                importFeedbackMuted = false;
                pendingImportCleanup = true;
            }
            runCleanup = pendingImportCleanup;
        } else {
            streamingBuild.completedBlocks += streamingBuild.currentRegionBlocks;
            nextIdx = streamingBuild.currentRegion + 1;
            if (nextIdx >= streamingBuild.plan->regionCount()) {
                const uint64_t doneTotal = streamingBuild.plan->totalBlocks();
                const size_t doneRegions = streamingBuild.plan->regionCount();
                prefetched = std::move(streamingBuild.prefetched);
                clearStreamingBuildLocked();
                streamingBuild.lastFinished = true;
                streamingBuild.lastTotalBlocks = doneTotal;
                streamingBuild.lastRegionCount = doneRegions;
                if (commandWriter.armed()) commandWriter.begin();
                else if (mapMaker.armed()) mapMaker.begin();
                importFeedbackMuted = commandWriter.active() || mapMaker.active();
                pendingImportCleanup = false;
            } else {
                plan = streamingBuild.plan;
                rate = streamingBuild.rate;
                if (streamingBuild.prefetchedRegion == nextIdx) {
                    prefetched = std::move(streamingBuild.prefetched);
                    streamingBuild.prefetchedRegion = SIZE_MAX;
                }
            }
        }
    }
    if (plan == nullptr) {
        if (prefetched.valid()) prefetched.wait();
        if (!runCleanup) return;
        static const std::array<std::string, 2> kCleanupCmds{
            "/tickingarea remove infinitecz_build",
            "/gamerule sendcommandfeedback true"
        };
        if (sendImportControl(startup, game, scope, admitted, worldRev, connection, kCleanupCmds)) {
            std::lock_guard lock(mutex);
            pendingImportCleanup = false;
        }
        return;
    }
    std::vector<std::string> nextCmds = prefetched.valid() ? prefetched.get() : plan->compileRegion(nextIdx);
    std::lock_guard lock(mutex);
    if (!streamingBuild.active || streamingBuild.plan != plan || streamingBuild.currentRegion + 1 != nextIdx) return;
    streamingBuild.currentRegion = nextIdx;
    streamingBuild.currentRegionBlocks = plan->region(nextIdx).blockCount;
    streamingBuild.scope = *scope;
    if (nextIdx + 1 < plan->regionCount()) {
        const size_t pf = nextIdx + 1;
        streamingBuild.prefetched = std::async(std::launch::async, [plan, pf] { return plan->compileRegion(pf); });
        streamingBuild.prefetchedRegion = pf;
    }
    commands.start(*scope, std::move(nextCmds), rate, BuildingCommands::Clock::now());
}

void BuildingFeature::advanceExecution(Startup& startup, void* game) {
    const uint64_t worldRev = startup.worlds.revision();
    const std::optional<uint64_t> connection = startup.worlds.connectionGeneration(worldRev);
    const bool authorized = startup.authentication.authorized();
    std::optional<BuildingCommands::Scope> scope;
    if (connection && authorized) scope = {worldRev, *connection, startup.authentication.resourceGeneration()};
    const bool admitted = scope && startup.visibleWorld;

    if (!commands.busy()) {
        if (commandWriter.active()) { commandWriter.tick(startup, game, scope, admitted, worldRev, connection); return; }
        if (mapMaker.active()) { mapMaker.tick(startup, game, scope, admitted, worldRev, connection); return; }
        advanceIdleExecution(startup, game, scope, admitted, worldRev, connection);
        return;
    }

    bool needMute = false;
    {
        std::lock_guard lock(mutex);
        needMute = pendingImportMute;
    }
    if (needMute) {
        static const std::array<std::string, 2> kMuteCmd{"/gamerule sendcommandfeedback false", "/gamemode c @s"};
        if (sendImportControl(startup, game, scope, admitted, worldRev, connection, kMuteCmd)) {
            std::lock_guard lock(mutex);
            pendingImportMute = false;
        }
    }

    const BuildingCommands::Time now = BuildingCommands::Clock::now();
    commands.advance(scope, admitted, now, {});
    if (!commands.busy()) {
        persistResumeCheckpoint();
        return;
    }
    assert(scope);
    if (!startup.inventoryPort.native.hasSender()) return;
    const std::optional<WorldSession::Snapshot> identity = startup.worlds.snapshot(game);
    if (!identity) return;
    void* client = startup.clients.primary(game);
    const auto chunkReady = [&](const BuildingCommands::ChunkBarrier& barrier) {
        if (barrier.hasTeleport && startup.playerEnvironment.ready(PlayerEnvironment::Kind::Spatial)) {
            try {
                const PlayerEnvironment::Position pos = startup.playerEnvironment.playerPosition(identity->player);
                const float dx = pos.point[0] - (static_cast<float>(barrier.tpX) + 0.5f);
                const float dz = pos.point[2] - (static_cast<float>(barrier.tpZ) + 0.5f);
                if (dx * dx + dz * dz > 16.0f) return false;
            } catch (const Error&) { return false; }
        }
        if (!client || !startup.playerEnvironment.ready(PlayerEnvironment::Kind::Blocks)) return true;
        constexpr int32_t halfSpan = (building::StreamingImport::regionSpanChunks * 16) / 2;
        int32_t minX = barrier.hasTeleport ? barrier.tpX - halfSpan : barrier.minX;
        int32_t maxX = barrier.hasTeleport ? barrier.tpX + halfSpan : barrier.maxX;
        int32_t minZ = barrier.hasTeleport ? barrier.tpZ - halfSpan : barrier.minZ;
        int32_t maxZ = barrier.hasTeleport ? barrier.tpZ + halfSpan : barrier.maxZ;
        if (barrier.hasBounds && barrier.hasTeleport) {
            minX = std::max(barrier.minX, minX); maxX = std::min(barrier.maxX, maxX);
            minZ = std::max(barrier.minZ, minZ); maxZ = std::min(barrier.maxZ, maxZ);
        }
        const int32_t probeY = barrier.hasBounds ? barrier.probeY : barrier.tpY;
        return startup.playerEnvironment.regionChunksLoaded(identity->player, client, minX, minZ, maxX, maxZ, probeY);
    };
    const auto transmitAuthorized = [&](size_t count, const std::function<bool(size_t)>& arm,
                                        const std::function<void()>& transmit) {
        bool armed = false;
        const auto commit = [&] {
            if (!startup.visibleWorld || startup.worlds.revision() != worldRev ||
                startup.worlds.connectionGeneration(worldRev) != connection || !arm(count)) return;
            transmit();
            armed = true;
        };
        try {
            startup.authentication.publishResources(scope->authorization, commit);
        } catch (const Error& error) {
            if (error.code != "auth_required" && error.code != "auth_capability" && error.code != "auth_changed") throw;
            commands.cancel();
        }
        return armed;
    };
    commands.advance(scope, admitted, now, [&](std::span<const std::string> batch, std::string_view uuid,
        const std::function<bool(size_t)>& arm) {
        return startup.buildingRpc.send(identity->player, batch, uuid,
            [&](size_t count, const std::function<void()>& transmit) {
                return transmitAuthorized(count, arm, transmit);
            });
    }, chunkReady);
    persistResumeCheckpoint();
}

}
