#pragma once

#include "platform/net/BuildingRpc.h"
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace infinite {

class BuildingCommands {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    struct Scope {
        uint64_t world, connection, authorization;
        bool operator==(const Scope&) const = default;
    };
    enum class State { Idle, Running, Waiting, Complete, Failed, Cancelled, Uncertain };
    struct Status {
        State state;
        uint64_t operation;
        size_t confirmed, total;
        uint32_t blocksPerSecond;
        bool cancelling, resumable;
        std::string error;
    };
    struct ChunkBarrier {
        bool hasTeleport = false;
        int32_t tpX = 0, tpY = 0, tpZ = 0;
        bool hasBounds = false;
        int32_t minX = 0, minZ = 0, maxX = 0, maxZ = 0, probeY = 0;
    };
    struct Checkpoint {
        size_t confirmed;
        uint32_t blocksPerSecond;
        std::shared_ptr<const std::vector<std::string>> commands;
    };
    using Send = std::function<bool(std::span<const std::string>, std::string_view,
        const std::function<bool(size_t)>&)>;
    using ReadyCheck = std::function<bool(const ChunkBarrier&)>;

    explicit BuildingCommands(uint64_t operationSeed = 0) : sequence(operationSeed) {}
    uint64_t start(Scope scope, std::vector<std::string> commands, uint32_t blocksPerSecond, Time now);
    uint64_t resume(Scope scope, uint32_t blocksPerSecond, Time now);
    void cancel();
    void clear();
    void advance(std::optional<Scope> current, bool admitted, Time now, const Send& send,
        const ReadyCheck& readyCheck = {});
    void receive(Scope scope, const net::BuildingReply& reply);
    void invalidReply(Scope scope);
    Status status() const;
    std::optional<Checkpoint> checkpoint() const;
    void restore(Checkpoint checkpoint);
    bool busy() const;
    bool waitingForChunks() const;
    static const char* name(State state);

private:
    bool arm(uint64_t operation, std::string_view uuid, size_t commandCount, std::chrono::milliseconds settleDelay,
        bool consumeTokens, Time now, std::optional<std::pair<int32_t, int32_t>> teleportXZ,
        std::optional<ChunkBarrier> barrier);
    void finish(State next, std::string reason);
    mutable std::mutex mutex;
    Scope scope{};
    State state = State::Idle;
    uint64_t sequence = 0;
    size_t confirmed = 0;
    size_t pendingCount = 0;
    uint32_t blocksPerSecond = 20;
    double tokens = 1;
    std::shared_ptr<const std::vector<std::string>> commands;
    std::string pending, error;
    bool cancelling = false;
    Time deadline{}, lastRefill{}, pauseUntil{};
    std::optional<ChunkBarrier> activeBarrier;
    Time barrierReadySince{}, barrierDeadline{};
    std::optional<std::pair<int32_t, int32_t>> lastTeleportXZ;
    std::optional<uint64_t> uncertainConnection;
};

}
