#pragma once

#include "FeatureRegistry.h"
#include "services/Breeding.h"
#include "services/EventHistory.h"
#include "services/PlayerActions.h"
#include <mutex>

namespace infinite::game {

class AutoBreedFeature {
public:
    static Feature descriptor();

private:
    using Transactions = InventoryTransactions;
    using Time = Transactions::Time;
    enum class Phase { Prepare, Feed, Wait, Prank, Restore };
    struct Actor {
        uintptr_t registry, mode;
        uint32_t entity;
        bool operator==(const Actor&) const = default;
    };
    struct Run {
        Transactions::Session scope;
        Actor actor;
        uint64_t id, userSequence;
        std::optional<breeding::Animal> animal;
        bool prank;
        uint8_t original, selected;
        farming::Item originalItem, food;
        Phase phase = Phase::Prepare;
        Time started, deadline{};
        std::optional<uint8_t> alternativeSelection{};
    };
    struct Pending {
        Transactions::Ticket ticket;
        uint64_t run;
        std::optional<uint8_t> selected;
        bool restoring;
    };
    static bool ready(const Startup& startup);
    static Actor actor(const Startup& startup, void* player);
    Json status(bool available, bool prankAvailable) const;
    void toggle(Startup& startup);
    void reset(Startup& startup, FeatureReset reason);
    void cancel(Startup& startup);
    void finish(Startup& startup);
    void restore(std::string reason);
    void collect(Startup& startup);
    void tick(Startup& startup, void* game);
    void update(Startup& startup, void* player, Transactions::Session scope);
    void begin(Startup& startup, void* player, Transactions::Session scope, const breeding::Position& origin);
    bool feedingAvailable(const farming::Inventory& inventory, const breeding::Position& origin) const;
    void prepare(Startup& startup, const farming::Inventory& inventory);
    bool enqueue(Startup& startup, const Transactions::Operation& operation, std::optional<uint8_t> selected, bool restoring);
    void submit(Startup& startup, const breeding::Position& origin);
    bool permit(Startup& startup, void* player, void* client, uint64_t run, uint64_t target);
    void restoreSlot(Startup& startup, void* player);
    void publish(const breeding::Animal& animal);
    std::optional<breeding::Animal> refresh(Startup& startup, void* player, uint64_t key) const;

    mutable std::mutex mutex;
    bool enabled = false;
    uint64_t serial = 0;
    std::optional<Run> active;
    std::optional<Pending> pending;
    PlayerActions::Handle action;
    std::vector<breeding::Animal> animals;
    breeding::Attempts attempts;
    Time nextSample{}, nextScan{}, nextAttack{}, lastUpdate{}, pausedUntil{};
    std::string error;
    EventHistory history;
};

}
