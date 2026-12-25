#pragma once

#include "FeatureRegistry.h"
#include "services/HotbarRefill.h"
#include <mutex>

namespace infinite::game {

class HotbarRefillFeature {
public:
    static Feature descriptor();

private:
    static bool ready(const Startup& startup);
    Json status(bool ready) const;
    void toggle(Startup& startup);
    void reset(Startup& startup, FeatureReset reason);
    void tick(Startup& startup, void* game);
    void cancel(Startup& startup);
    void collect(Startup& startup);
    mutable std::mutex mutex;
    bool enabled = false;
    HotbarRefill policy;
    struct Pending {
        InventoryTransactions::Ticket ticket;
        uint64_t world;
        InventoryTransactions::Transfer move;
    };
    std::optional<Pending> pending;
    InventoryTransactions::Time nextSample{};
    uint64_t completed = 0;
    std::string error;
};

}
