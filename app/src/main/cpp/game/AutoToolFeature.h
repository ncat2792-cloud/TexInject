#pragma once

#include "FeatureRegistry.h"
#include "MiningObservation.h"
#include "services/InventoryTransactions.h"
#include <mutex>

namespace infinite::game {

class AutoToolFeature {
public:
    static Feature descriptor();
    static Json rankTools(Startup& startup, const cJSON& request);

private:
    using Transactions = InventoryTransactions;
    enum class Work { Select, Move, Restore };
    struct Pending {
        Transactions::Ticket ticket;
        uint64_t world;
        Work work;
        uint8_t slot;
    };
    struct Actor {
        uintptr_t registry, mode;
        uint32_t entity;
        bool operator==(const Actor&) const = default;
    };
    static bool ready(const Startup& startup);
    Json status(bool available) const;
    void toggle(Startup& startup);
    void reset(Startup& startup, FeatureReset reason);
    void tick(Startup& startup, void* game);
    void update(Startup& startup, void* client, void* player, uint64_t revision, uint64_t connection);
    void collect(Startup& startup);
    void cancel(Startup& startup);
    void release(Startup& startup);
    void restore(Startup& startup, Transactions::Session scope, uint8_t selected);
    void score(Startup& startup, void* client, void* player, const MiningObservation::Pulse& pulse,
        Transactions::Session scope);
    bool enqueue(Startup& startup, Transactions::Session scope, const Transactions::Operation& operation,
        Work work, uint8_t slot);
    mutable std::mutex mutex;
    bool enabled = false, suppressed = false, backpackBlocked = false;
    uint64_t world = 0, sequence = 0;
    Actor actor{};
    std::optional<uint8_t> original, automatic, movedSlot;
    std::optional<Pending> pending;
    Transactions::Time nextScore{};
    std::string error;
};

}
