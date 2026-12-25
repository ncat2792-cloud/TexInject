#pragma once

#include "GameClient.h"
#include "WorldSession.h"
#include "core/Json.h"
#include "platform/auth/Session.h"

namespace infinite::game {

class NightVision {
public:
    NightVision(auth::Session& authentication, GameClient& clients, WorldSession& worlds)
        : authentication(authentication), clients(clients), worlds(worlds) {}
    void install(Signatures& signatures);
    void setEnabled(bool value);
    Json status() const;

    void tick(void* game);
private:
    auth::Session& authentication;
    GameClient& clients;
    WorldSession& worlds;
    std::atomic<bool> installed{false}, enabled{false}, refresh{false};
    uintptr_t construct = 0, add = 0;
    uint64_t worldRevision = 0;
    std::chrono::steady_clock::time_point nextApply{};
};

}
