#pragma once

#include "FeatureRegistry.h"
#include "services/EventHistory.h"
#include "services/PlayerActions.h"
#include <array>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace infinite::game {

class ScriptPlayerActions {
public:
    static Feature descriptor();
    Json script(Startup& startup, const cJSON& request);
    void retire(const std::string& owner);
    void observeAttack(uint64_t world, std::array<double, 3> point);
    void observeFishingBite(uint64_t world, uint32_t entity);
    Json events(Startup& startup, std::string_view type, std::string_view world, std::string_view cursor);
    void tick(Startup& startup, void* game);
    void reset(FeatureReset reason);

private:
    struct Entry {
        std::string owner;
        PlayerActions::Kind kind;
        uint64_t world;
        PlayerActions::Handle handle;
    };
    struct PlayerState {
        uint64_t world = 0;
        std::string entityLife;
        bool valid = false;
        bool onGround = false;
        bool usingItem = false;
        double feetY = 0;
        double health = 0;
        uint64_t miningSequence = 0;
        std::array<int32_t, 3> miningBlock{};
        bool mining = false;
    };

    static const char* kindName(PlayerActions::Kind kind);
    static const char* stateName(PlayerActions::State state);
    static PlayerActions::Kind parseKind(std::string_view name);
    static Json describeTicket(const std::string& ticket, const Entry& entry);
    void pruneOwner(const std::string& owner);

    mutable std::mutex mutex;
    uint64_t nextTicket = 0;
    std::map<std::string, Entry> tickets;
    EventHistory attackHistory;
    EventHistory swingHistory;
    EventHistory jumpHistory;
    EventHistory hurtHistory;
    EventHistory itemReleaseHistory;
    EventHistory fishingBiteHistory;
    PlayerState sampled;
};

}
