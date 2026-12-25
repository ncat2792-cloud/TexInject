#pragma once

#include "FeatureRegistry.h"
#include "MiningObservation.h"
#include "services/Farming.h"
#include "services/EventHistory.h"
#include "services/PlayerActions.h"
#include <mutex>

namespace infinite::game {

class AutoFarmerFeature {
public:
    static Feature descriptor();
    bool intercept(Startup& startup, void* game, void* mode, const MiningObservation::Position& position, uint8_t face);
    Json events(uint64_t world, std::string_view expectedWorld, std::string_view cursor);

private:
    using Transactions = InventoryTransactions;
    using Time = Transactions::Time;
    using Position = farming::Position;
    enum class Phase { Tool, Harvest, WaitHarvest, Seed, Plant, WaitPlant, Restore };
    enum class Surface { Mature, Empty, Planted, Other, Unavailable };
    struct Actor {
        uintptr_t registry, mode;
        uint32_t entity;
        bool operator==(const Actor&) const = default;
    };
    struct Run {
        Transactions::Session scope;
        Actor actor;
        uint64_t id, userSequence;
        Position target;
        farming::Crop crop;
        uint8_t face, original, selected;
        farming::Item originalItem, expected;
        Phase phase = Phase::Tool;
        Time started, deadline{}, nextSeed{}, nextPlant{};
        unsigned plantAttempts = 0;
        std::optional<uint8_t> alternativeSelection{};
    };
    struct Pending {
        Transactions::Ticket ticket;
        uint64_t run;
        std::optional<uint8_t> selected;
        Phase next;
    };
    struct Deferred { Position target; Time until; };
    static bool ready(const Startup& startup);
    static Actor actor(const Startup& startup, void* player);
    Json status(bool available) const;
    void toggle(Startup& startup);
    void reset(Startup& startup, FeatureReset reason);
    void tick(Startup& startup, void* game);
    void update(Startup& startup, void* client, void* player, Transactions::Session scope);
    void collect(Startup& startup);
    void cancel(Startup& startup);
    void finish(Startup& startup);
    void restore(std::string reason, bool defer);
    bool begin(Startup& startup, void* player, Transactions::Session scope, Position target, farming::Crop crop, uint8_t face);
    bool enqueue(Startup& startup, const Transactions::Operation& operation, std::optional<uint8_t> selected, Phase next);
    void choose(Startup& startup, const farming::Inventory& inventory, bool seed);
    void prepareItem(Startup& startup, const farming::Inventory& inventory, uint16_t source, Phase next);
    void submit(Startup& startup, bool planting);
    bool permit(Startup& startup, void* player, void* client, uint64_t run, bool planting);
    void restoreSlot(Startup& startup, void* player);
    Surface surface(Startup& startup, void* player, void* client, Position target, farming::Crop crop) const;
    std::optional<std::pair<Position, farming::Crop>> find(Startup& startup, void* player, void* client);
    void publish(bool replanted);

    mutable std::mutex mutex;
    bool enabled = false;
    uint64_t serial = 0;
    std::optional<Run> active;
    std::optional<Pending> pending;
    PlayerActions::Handle action;
    farming::Scan scan;
    std::optional<Position> scanPending;
    std::array<std::optional<Deferred>, 8> deferred{};
    size_t nextDeferred = 0;
    Time pausedUntil{};
    std::string error;
    EventHistory history;
};

}
