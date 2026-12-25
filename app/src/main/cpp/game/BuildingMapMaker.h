#pragma once

#include "services/BuildingCommands.h"
#include "services/InventoryTransactions.h"
#include "services/PlayerActions.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace infinite::game {

class Startup;

/** Automates post-import 128x128 map creation, silent anvil rename, and chest storage. */
class BuildingMapMaker {
public:
    struct Tile {
        int32_t col = 0;
        int32_t row = 0;
    };

    struct Plan {
        std::vector<Tile> tiles;
        int32_t minCol = 0;
        int32_t minRow = 0;
        int32_t maxY = 64;
        uint64_t worldRev = 0;
        uint64_t authorization = 0;
    };

    struct Status {
        bool active = false;
        bool finished = false;
        bool failed = false;
        uint64_t completedTiles = 0;
        uint64_t totalTiles = 0;
        std::string stageDetail;
        std::string error;
    };

    static std::array<int32_t, 3> alignOriginToMapGrid(
        const std::array<int32_t, 3>& origin,
        const std::array<int32_t, 3>& localMin);

    static Plan buildPlan(
        const std::array<int32_t, 3>& worldMin,
        const std::array<int32_t, 3>& worldMax,
        uint64_t worldRev,
        uint64_t authorization);

    void arm(Plan plan);
    bool begin();
    void cancel(Startup* startup = nullptr);
    void reset();

    bool armed() const;
    bool active() const;
    Status status() const;

    void tick(Startup& startup, void* game,
        const std::optional<BuildingCommands::Scope>& scope,
        bool admitted, uint64_t worldRev,
        const std::optional<uint64_t>& connection);

private:
    enum class Phase : uint8_t {
        Idle, Armed,
        TeleportBuildSite, WaitBuildSite, PlacePlatform, WaitPlatform, PlaceContainers, WaitContainersPlaced,
        TeleportTile, WaitTileLoad, EquipEmptyMap, WaitEquip, UseEmptyMap, WaitFilledMap,
        HoldFilledMapEquip, WaitHoldEquip, HoldFilledMap,
        TeleportAnvil, WaitAtAnvil,
        OpenAnvil, WaitAnvilOpen, PutAnvilMap, WaitAnvilInput, RenameAnvilMap,
        WaitAnvilRename, TakeAnvilResult, WaitAnvilResult, CloseAnvil, WaitAnvilClosed, WaitAnvilToChest,
        EquipRenamedMap, WaitRenamedEquip, TeleportChest, WaitAtChest,
        OpenChest, WaitChestOpen, StoreMap, WaitStoreConfirm, CloseChest, WaitChestClosed,
        Complete, Failed
    };

    enum class EquipStep : uint8_t { Ready, Queued, Retry };
    struct EquipResult {
        EquipStep step = EquipStep::Retry;
        std::optional<InventoryTransactions::Ticket> ticket;
        int nextSlot = -1;
    };

    static EquipResult enqueueEquipToHotbar(Startup& startup, void* player,
        const InventoryTransactions::Session& invSession, int sourceSlot, int firstEmptyHotbarSlot);
    static bool submitOpenBlock(Startup& startup, void* player, uint64_t worldRev,
        const std::array<int32_t, 3>& blockPos, PlayerActions::Handle& out);
    static bool playerNear(Startup& startup, void* player, const std::array<int32_t, 3>& target, float maxDist);
    static bool blockMatches(Startup& startup, void* player, void* client,
        const std::array<int32_t, 3>& pos, std::string_view expected);
    static std::string tpCenteredCommand(const std::array<int32_t, 3>& pos);
    static std::string formatMapTileName(const Tile& tile, const Plan& plan);

    std::array<int32_t, 3> chestPositionFor(size_t tileIndex) const;
    std::array<int32_t, 3> anvilPosition() const;
    std::array<int32_t, 3> anvilStandPosition() const;
    std::array<int32_t, 3> chestStandPositionFor(size_t tileIndex) const;

    bool tickAnvil(Startup& startup, void* player, uint64_t worldRev,
        std::chrono::steady_clock::time_point now);
    bool tickChestStorage(Startup& startup, void* client, void* player, uint64_t worldRev,
        const std::optional<uint64_t>& connection, const InventoryTransactions::Session& invSession,
        std::chrono::steady_clock::time_point now);
    bool sendCommands(Startup& startup, void* player, uint64_t worldRev,
        const std::optional<uint64_t>& connection, uint64_t authorization,
        std::span<const std::string> batch);
    void failLocked(Startup* startup, std::string reason);
    std::string stageTextLocked() const;

    mutable std::mutex mutex;
    Phase phase = Phase::Idle;
    Plan plan{};
    size_t cursor = 0;
    uint64_t commandSeq = 0;
    std::chrono::steady_clock::time_point waitUntil{};
    std::chrono::steady_clock::time_point deadline{};
    std::chrono::steady_clock::time_point retryAt{};
    std::chrono::steady_clock::time_point closeFallbackAt{};
    bool arrivedReady = false;
    bool containerRetried = false;
    std::array<int, 36> filledCountsBefore{};
    int filledMapSlot = -1;
    int64_t currentMapUuid = -1;
    std::optional<InventoryTransactions::Ticket> invTicket;
    PlayerActions::Handle actionHandle;
    bool containerArmed = false;
    bool pendingRetire = false;
    bool feedbackMutedByMaker = false;
    std::string errorText;
};

} // namespace infinite::game
