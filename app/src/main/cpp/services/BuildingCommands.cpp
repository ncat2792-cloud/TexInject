#include "BuildingCommands.h"
#include "core/Json.h"
#include <cassert>

namespace infinite {
namespace {
constexpr size_t maximumBatchCommands = 512;
constexpr size_t maximumBatchBytes = 4U * 1024U * 1024U;
constexpr double maximumTokenBurst = 512;
constexpr int64_t shortJumpDistanceBlocks = 96;
constexpr std::chrono::milliseconds shortRegionSettleDelay{350};
constexpr std::chrono::milliseconds longRegionSettleDelay{1100};
constexpr std::chrono::milliseconds barrierProbeDelay{200};
constexpr std::chrono::milliseconds barrierSettleDelay{350};
constexpr std::chrono::seconds barrierTimeout{180};

bool active(BuildingCommands::State state) {
    return state == BuildingCommands::State::Running || state == BuildingCommands::State::Waiting;
}

bool isPrepareCommand(std::string_view command) {
    return command.starts_with("/tickingarea ") || command.starts_with("/tp ") ||
        command.starts_with("/gamerule ") || command.starts_with("/gamemode ");
}

bool requiresSettle(std::string_view command) {
    return command.starts_with("/tickingarea add ") || command.starts_with("/tp ");
}

bool parseIntToken(std::string_view text, size_t& pos, int32_t& out) {
    while (pos < text.size() && text[pos] == ' ') ++pos;
    if (pos >= text.size()) return false;
    bool negative = false;
    if (text[pos] == '-') { negative = true; ++pos; }
    if (pos >= text.size() || text[pos] < '0' || text[pos] > '9') return false;
    int64_t value = 0;
    while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
        value = value * 10 + (text[pos] - '0');
        ++pos;
    }
    if (pos < text.size() && text[pos] == '.') {
        ++pos;
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') ++pos;
    }
    out = static_cast<int32_t>(negative ? -value : value);
    return true;
}

void parseBarrierCommand(std::string_view command, BuildingCommands::ChunkBarrier& barrier) {
    constexpr std::string_view tpPrefix = "/tp @s ";
    if (command.starts_with(tpPrefix)) {
        size_t pos = tpPrefix.size();
        int32_t x = 0, y = 0, z = 0;
        if (parseIntToken(command, pos, x) && parseIntToken(command, pos, y) && parseIntToken(command, pos, z)) {
            barrier.hasTeleport = true;
            barrier.tpX = x;
            barrier.tpY = y;
            barrier.tpZ = z;
        }
        return;
    }
    constexpr std::string_view tickPrefix = "/tickingarea add ";
    if (command.starts_with(tickPrefix)) {
        size_t pos = tickPrefix.size();
        int32_t x0 = 0, y0 = 0, z0 = 0, x1 = 0, y1 = 0, z1 = 0;
        if (parseIntToken(command, pos, x0) && parseIntToken(command, pos, y0) && parseIntToken(command, pos, z0) &&
            parseIntToken(command, pos, x1) && parseIntToken(command, pos, y1) && parseIntToken(command, pos, z1)) {
            barrier.hasBounds = true;
            barrier.minX = std::min(x0, x1);
            barrier.maxX = std::max(x0, x1);
            barrier.minZ = std::min(z0, z1);
            barrier.maxZ = std::max(z0, z1);
            barrier.probeY = y0;
        }
    }
}
}

const char* BuildingCommands::name(State state) {
    switch (state) {
    case State::Idle: return "idle";
    case State::Running: return "running";
    case State::Waiting: return "waiting";
    case State::Complete: return "completed";
    case State::Failed: return "failed";
    case State::Cancelled: return "cancelled";
    case State::Uncertain: return "uncertain";
    }
    std::terminate();
}

uint64_t BuildingCommands::start(Scope next, std::vector<std::string> plan, uint32_t rate, Time now) {
    assert(next.world && next.connection && next.authorization && !plan.empty());
    assert(rate >= 1 && rate <= 200000);
    std::lock_guard lock(mutex);
    if (active(state)) throw Error("building_busy", "已有建筑命令正在执行");
    if (uncertainConnection == next.connection)
        throw Error("building_uncertain", "此连接存在结果不确定的建筑命令");
    if (uncertainConnection && uncertainConnection != next.connection) uncertainConnection.reset();
    commands = std::make_shared<const std::vector<std::string>>(std::move(plan));
    blocksPerSecond = rate;
    tokens = 1;
    lastRefill = now;
    pauseUntil = Time{};
    activeBarrier.reset();
    barrierReadySince = Time{};
    barrierDeadline = Time{};
    scope = next;
    confirmed = 0;
    pendingCount = 0;
    cancelling = false;
    pending.clear();
    error.clear();
    state = State::Running;
    return ++sequence;
}

uint64_t BuildingCommands::resume(Scope next, uint32_t rate, Time now) {
    assert(next.world && next.connection && next.authorization);
    assert(rate >= 1 && rate <= 200000);
    std::lock_guard lock(mutex);
    if (state != State::Cancelled && state != State::Failed)
        throw Error("building_not_resumable", "只有已取消或明确失败的施工可以恢复");
    if (uncertainConnection == next.connection)
        throw Error("building_uncertain", "此连接存在结果不确定的建筑命令");
    assert(confirmed < commands->size());
    if (uncertainConnection) uncertainConnection.reset();
    scope = next;
    blocksPerSecond = rate;
    tokens = 1;
    lastRefill = now;
    pauseUntil = Time{};
    activeBarrier.reset();
    barrierReadySince = Time{};
    barrierDeadline = Time{};
    cancelling = false;
    pendingCount = 0;
    pending.clear();
    error.clear();
    state = State::Running;
    return ++sequence;
}

void BuildingCommands::finish(State next, std::string reason) {
    state = next;
    error = std::move(reason);
    pendingCount = 0;
    pauseUntil = Time{};
    activeBarrier.reset();
    barrierReadySince = Time{};
    barrierDeadline = Time{};
    pending.clear();
    if (next == State::Uncertain) uncertainConnection = scope.connection;
}

void BuildingCommands::clear() {
    std::lock_guard lock(mutex);
    state = State::Idle;
    confirmed = 0;
    pendingCount = 0;
    blocksPerSecond = 20;
    tokens = 1;
    commands.reset();
    pending.clear();
    scope = {};
    error.clear();
    cancelling = false;
    pauseUntil = Time{};
    activeBarrier.reset();
    barrierReadySince = Time{};
    barrierDeadline = Time{};
    lastTeleportXZ.reset();
}

void BuildingCommands::cancel() {
    std::lock_guard lock(mutex);
    if (!active(state)) return;
    cancelling = true;
    if (state == State::Running) finish(State::Cancelled, "building_cancelled");
}

bool BuildingCommands::arm(uint64_t operation, std::string_view uuid, size_t commandCount,
    std::chrono::milliseconds settleDelay, bool consumeTokens, Time now,
    std::optional<std::pair<int32_t, int32_t>> teleportXZ, std::optional<ChunkBarrier> barrier) {
    std::lock_guard lock(mutex);
    if (sequence != operation || state != State::Running || cancelling) return false;
    assert(commandCount > 0 && commandCount <= commands->size() - confirmed);
    pending = uuid;
    confirmed += commandCount;
    if (consumeTokens) tokens = std::max(0.0, tokens - static_cast<double>(commandCount));
    if (teleportXZ) lastTeleportXZ = teleportXZ;
    if (confirmed == commands->size()) {
        finish(State::Complete, "");
        return true;
    }
    if (barrier && (barrier->hasTeleport || barrier->hasBounds)) {
        activeBarrier = *barrier;
        barrierReadySince = Time{};
        barrierDeadline = now + barrierTimeout;
        pauseUntil = now + barrierProbeDelay;
    } else if (settleDelay.count() > 0) {
        pauseUntil = now + settleDelay;
    }
    return true;
}

void BuildingCommands::advance(std::optional<Scope> current, bool admitted, Time now, const Send& send,
    const ReadyCheck& readyCheck) {
    std::unique_lock lock(mutex);
    if (!active(state)) return;
    if (current != scope || !admitted) {
        const State next = state == State::Waiting ? State::Uncertain : State::Cancelled;
        finish(next, "building_context_changed");
        return;
    }
    const Time refillTime = std::max(now, lastRefill);
    const double elapsed = std::chrono::duration<double>(refillTime - lastRefill).count();
    tokens = std::min(maximumTokenBurst, tokens + elapsed * blocksPerSecond);
    lastRefill = refillTime;
    if (state == State::Waiting) {
        if (now >= deadline) finish(State::Uncertain, "building_ack_timeout");
        return;
    }
    if (!send || refillTime < pauseUntil) return;
    if (activeBarrier) {
        if (!readyCheck) {
            activeBarrier.reset();
        } else {
            const ChunkBarrier barrier = *activeBarrier;
            const uint64_t op = sequence;
            lock.unlock();
            const bool loaded = readyCheck(barrier);
            lock.lock();
            if (sequence != op || state != State::Running || !activeBarrier) return;
            if (!loaded) {
                barrierReadySince = Time{};
                if (refillTime >= barrierDeadline) {
                    finish(State::Failed, "building_chunk_load_timeout");
                }
                return;
            }
            if (barrierReadySince == Time{}) {
                barrierReadySince = refillTime;
                return;
            }
            if (refillTime - barrierReadySince < barrierSettleDelay) return;
            activeBarrier.reset();
            barrierReadySince = Time{};
            tokens = std::min(tokens, 1.0);
        }
    }
    const uint64_t operation = sequence;
    const bool prepare = isPrepareCommand((*commands)[confirmed]);
    const size_t availableTokens = static_cast<size_t>(tokens);
    if (!prepare && availableTokens == 0) return;
    const size_t batchLimit = prepare ? std::min(commands->size() - confirmed, maximumBatchCommands) :
        std::min({commands->size() - confirmed, maximumBatchCommands, availableTokens});
    std::vector<std::string> batch;
    batch.reserve(batchLimit);
    size_t bytes = 0;
    bool settleAfter = false;
    ChunkBarrier parsedBarrier{};
    for (size_t index = confirmed; index < commands->size() && batch.size() < batchLimit; ++index) {
        const std::string& entry = (*commands)[index];
        if (isPrepareCommand(entry) != prepare) break;
        if (entry.size() > maximumBatchBytes - bytes) break;
        bytes += entry.size();
        settleAfter = settleAfter || requiresSettle(entry);
        if (prepare) parseBarrierCommand(entry, parsedBarrier);
        batch.push_back(entry);
    }
    std::optional<std::pair<int32_t, int32_t>> batchTeleportXZ;
    if (parsedBarrier.hasTeleport) batchTeleportXZ = std::pair<int32_t, int32_t>{parsedBarrier.tpX, parsedBarrier.tpZ};
    std::chrono::milliseconds settleDelay{0};
    if (settleAfter) {
        settleDelay = longRegionSettleDelay;
        if (batchTeleportXZ && lastTeleportXZ) {
            const int64_t dx = std::abs(int64_t{batchTeleportXZ->first} - lastTeleportXZ->first);
            const int64_t dz = std::abs(int64_t{batchTeleportXZ->second} - lastTeleportXZ->second);
            if (std::max(dx, dz) <= shortJumpDistanceBlocks) settleDelay = shortRegionSettleDelay;
        }
    }
    std::optional<ChunkBarrier> barrierOpt;
    if (parsedBarrier.hasTeleport || parsedBarrier.hasBounds) barrierOpt = parsedBarrier;
    assert(!batch.empty());
    const std::string uuid = std::string(net::buildingUuidPrefix) + std::to_string(operation) + '_' + std::to_string(confirmed);
    lock.unlock();
    const size_t commandCount = batch.size();
    const auto commit = [this, operation, uuid, commandCount, settleDelay, consume = !prepare, refillTime, batchTeleportXZ, barrierOpt]([[maybe_unused]] size_t submittedCount) {
        assert(submittedCount == commandCount);
        return arm(operation, uuid, commandCount, settleDelay, consume, refillTime, batchTeleportXZ, barrierOpt);
    };
    const bool submitted = send(batch, uuid, commit);
    if (submitted) return;
    lock.lock();
    if (sequence == operation && state == State::Running) finish(State::Failed, "building_not_submitted");
}

void BuildingCommands::receive(Scope received, const net::BuildingReply& reply) {
    std::lock_guard lock(mutex);
    if (state != State::Running || scope != received) return;
    if (reply.kind == net::BuildingReply::Kind::Unavailable) {
        finish(State::Failed, reply.reason);
        return;
    }
    // Bedrock returns executeResult=false for benign no-op /setblock, /fill, or /tickingarea remove.
}

void BuildingCommands::invalidReply(Scope received) {
    std::lock_guard lock(mutex);
    if (scope == received && state == State::Running) finish(State::Failed, "building_rpc_wire");
}

BuildingCommands::Status BuildingCommands::status() const {
    std::lock_guard lock(mutex);
    const size_t total = commands ? commands->size() : 0;
    const bool resumable = (state == State::Cancelled || state == State::Failed) && confirmed < total;
    return {state, sequence, confirmed, total, blocksPerSecond, cancelling, resumable, error};
}

std::optional<BuildingCommands::Checkpoint> BuildingCommands::checkpoint() const {
    std::lock_guard lock(mutex);
    if (state != State::Cancelled && state != State::Failed) return std::nullopt;
    assert(commands && confirmed < commands->size());
    return Checkpoint{confirmed, blocksPerSecond, commands};
}

void BuildingCommands::restore(Checkpoint saved) {
    assert(saved.commands && !saved.commands->empty());
    assert(saved.confirmed < saved.commands->size());
    assert(saved.blocksPerSecond >= 1 && saved.blocksPerSecond <= 200000);
    std::lock_guard lock(mutex);
    assert(state == State::Idle);
    commands = std::move(saved.commands);
    confirmed = saved.confirmed;
    blocksPerSecond = saved.blocksPerSecond;
    state = State::Cancelled;
    pendingCount = 0;
    tokens = 1;
    cancelling = false;
    pauseUntil = Time{};
    pending.clear();
    error.clear();
}

bool BuildingCommands::busy() const {
    std::lock_guard lock(mutex);
    return active(state);
}

bool BuildingCommands::waitingForChunks() const {
    std::lock_guard lock(mutex);
    return active(state) && activeBarrier.has_value();
}

}
