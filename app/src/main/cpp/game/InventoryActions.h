#pragma once

#include "FeatureRegistry.h"
#include "services/InventoryTransactions.h"
#include <map>
#include <mutex>

namespace infinite::game {

class InventoryActions {
public:
    static Feature descriptor();

private:
    struct Job {
        InventoryTransactions::Ticket ticket;
        uint64_t world;
        uint16_t moved;
        bool swapped;
        bool retired = false;
        std::optional<InventoryTransactions::Result> result;
        std::optional<InventoryTransactions::Select> selection{};
        bool cancelling = false;
    };
    enum class Lane { Transfer, Selection };
    using Jobs = std::map<std::pair<std::string, Lane>, Job>;
    Json submit(Startup& startup, const cJSON& request);
    Json select(Startup& startup, const cJSON& request);
    Json enqueue(Startup& startup, const std::string& owner, uint64_t world,
        const InventoryTransactions::Operation& operation, uint16_t moved, bool swapped);
    Json state(Startup& startup, const cJSON& request, bool cancel, Lane lane);
    void retire(Startup& startup, const std::string& owner);
    void reset(Startup& startup);
    void collect(Startup& startup);
    static Json response(const Job& job, InventoryTransactions::State state);
    std::mutex mutex;
    Jobs jobs;
};

}
