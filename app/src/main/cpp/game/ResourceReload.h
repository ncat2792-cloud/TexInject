#pragma once

#include "GameUpdate.h"
#include "GameClient.h"
#include "ResourceStack.h"
#include "WorldRender.h"
#include "WorldSession.h"

namespace infinite::game {

class ResourceReload {
public:
    ResourceReload(ResourceSource& source, ResourceStack& stacks, WorldRender& render, WorldSession& worlds,
        GameClient& clients);
    ~ResourceReload();
    void install(Signatures& signatures, HookManager& hooks, GameUpdate& update);
    Json request(resource::PackLibrary& library);
    void cancel(const std::string& request);
    bool busy() const;
    Json status() const;
    uint64_t iconRevision() const;
    Json scriptStatus() const;

private:
    struct State;
    std::unique_ptr<State> state;
};

}
