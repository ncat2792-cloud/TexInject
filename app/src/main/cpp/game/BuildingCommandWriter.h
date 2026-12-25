#pragma once

#include "NativeCommandBlock.h"
#include "building/BlockTransform.h"
#include "formats/IBuild.h"
#include "services/BuildingCommands.h"
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace infinite::game {

class Startup;

class BuildingCommandWriter {
public:
    struct Plan {
        std::vector<NativeCommandBlock::Record> records;
        uint64_t worldRev = 0;
        uint64_t authorization = 0;
    };
    struct Status {
        bool active = false;
        bool finished = false;
        bool failed = false;
        size_t written = 0;
        size_t total = 0;
        std::string stageDetail;
        std::string error;
    };

    static Plan buildPlan(std::span<const formats::IBuild::CommandBlock> source,
        const building::BlockTransform& transform, std::array<int32_t, 3> origin,
        uint64_t worldRev, uint64_t authorization);

    void arm(Plan plan);
    bool begin();
    void cancel();
    void reset();
    bool armed() const;
    bool active() const;
    Status status() const;

    void tick(Startup& startup, void* game,
        const std::optional<BuildingCommands::Scope>& scope,
        bool admitted, uint64_t worldRev,
        const std::optional<uint64_t>& connection);

private:
    enum class Phase { Idle, Armed, PrepareTarget, WaitTarget, WriteBurst, Complete, Failed };

    void failLocked(std::string reason);
    bool sendControl(Startup& startup, void* player, uint64_t worldRev,
        const std::optional<uint64_t>& connection, std::span<const std::string> batch);

    mutable std::mutex mutex;
    Phase phase = Phase::Idle;
    Plan plan;
    size_t cursor = 0;
    uint64_t commandSeq = 0;
    bool mutedFeedback = false;
    bool addedTickingArea = false;
    bool arrived = false;
    std::chrono::steady_clock::time_point settleUntil{};
    std::chrono::steady_clock::time_point retryAt{};
    std::chrono::steady_clock::time_point deadline{};
    std::string errorText;
};

} // namespace infinite::game
