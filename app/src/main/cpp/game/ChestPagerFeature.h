#pragma once

#include "FeatureRegistry.h"
#include "InventoryTransactionPort.h"
#include "services/ChestPlan.h"
#include "services/ChestDiscovery.h"
#include "services/PlayerActions.h"
#include "services/EventHistory.h"
#include <deque>

namespace infinite::game {

class ChestPagerFeature {
public:
    static Feature descriptor();
    static bool ready(const Startup& startup);
    void toggle(Startup& startup);
    void tick(Startup& startup, void* game);
    void reset(Startup& startup, FeatureReset reason);
    Json query(bool available, std::string_view name, const cJSON* arguments, std::string_view caller = {}) const;
    Json command(InventoryTransactions& transactions, std::string_view name, const cJSON& arguments, std::string_view caller = {});
    Json script(Startup& startup, const cJSON& arguments);
    Json retireOwner(Startup& startup, const cJSON& arguments);
    Json events(Startup& startup, const cJSON& arguments);
    Json search(const cJSON& arguments, const DisplayNames& names) const;
    Json scriptRead(std::string_view name, const cJSON& arguments, std::string_view caller) const;

private:
    using Transactions = InventoryTransactions;
    void collect(InventoryTransactions& transactions);
    void sample(Startup& startup, void* player, uint64_t world, uint64_t connection);
    void advance(InventoryTransactions& transactions);
    void stop(InventoryTransactions& transactions);
    void retire(Startup& startup);
    bool finishVisit(Startup& startup);
    void discover(Startup& startup, void* player, void* client);
    bool visit(Startup& startup, void* player, void* client, int target);
    void close(Startup& startup, void* player, void* client);
    bool submitOpen(Startup& startup, void* player, const chest::Location& target);
    void adopt(Startup& startup, void* player, void* client, const InventoryTransactionPort::Container& current);
    std::optional<chest::Location> location(Startup& startup, void* client, void* player, chest::Position position) const;
    void plan();
    Json status(bool available) const;
    Json read(bool available, std::string_view name, const cJSON* arguments, std::string_view caller) const;
    Json page(int index, bool inventoryOnly) const;
    Json result() const;
    void retain();
    struct Snapshot;
    const Snapshot& observedSnapshot(const cJSON& arguments) const;
    void begin(const chest::Plan& plan);
    void applied(const chest::Move& move);
    void publish();
    void event(std::string_view stage);
    bool matchesPlan() const;
    static Json slots(const chest::Slots& values);
    static Transactions::Slot slot(chest::Address address, const chest::Stock& item, uint64_t opening);
    mutable std::mutex mutex;
    bool enabled = false;
    uint64_t world = 0, revision = 0;
    std::optional<Transactions::Session> scope;
    std::optional<InventoryTransactionPort::Container> container;
    chest::Slots contents, backpack;
    chest::Slots plannedBackpack;
    struct Page {
        chest::Location location;
        chest::Slots slots;
        std::string state = "unread";
    };
    std::vector<Page> pages;
    std::vector<chest::Page> plannedPages;
    std::optional<chest::Discovery> discovery;
    bool discoveryComplete = false, preloading = false, cleanup = false;
    int active = -1, requested = -1;
    enum class Visit { Idle, Opening, Ready, Closing };
    Visit phase = Visit::Idle;
    bool owned = false;
    uint8_t closingWindow = 0;
    PlayerActions::Handle opening;
    Transactions::Time deadline{};
    struct Intent { std::string name; int page; bool all, cross; uint16_t slot; uint32_t count; chest::Stock item; };
    std::optional<Intent> intent;
    struct Snapshot {
        uint64_t session, revision;
        std::vector<chest::Slots> pages;
        chest::Slots backpack;
    };
    std::deque<Snapshot> snapshots;
    uint64_t session = 0, sessionSequence = 0;
    std::optional<Transactions::Ticket> pending;
    std::deque<chest::Move> moves;
    uint64_t order = 0;
    uint32_t acknowledged = 0, moved = 0;
    std::string outcome = "idle", error;
    std::string operationOwner;
    bool operationRetired = false;
    std::map<std::string, Json> results;
    EventHistory history;
    Transactions::Time nextDiscovery{};
};

}
