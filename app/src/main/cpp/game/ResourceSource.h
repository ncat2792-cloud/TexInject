#pragma once

#include "HookManager.h"
#include "Signatures.h"
#include "PackOrder.h"
#include "platform/auth/Session.h"
#include "platform/resource/PackLibrary.h"
#include <atomic>
#include <string>

namespace infinite::game {

class ResourceStack;

struct ResourceSelection {
    uint64_t session;
    resource::LibrarySelection library;
    std::vector<PackIdentity> enabled, managed;
};

class ResourceSource {
public:
    ResourceSource(std::string dataDirectory, auth::Session& session);
    void install(Signatures& signatures, HookManager& hooks);
    void prepare(resource::PackLibrary& library);
    enum class State { Preparing, Active, DirectoryUnavailable, InvalidSelection };
    void release() { state.store(State::Active, std::memory_order_release); }
    bool enabled() const;
    std::atomic<State> state{State::Preparing};
    std::atomic<uintptr_t> directoryTable{0};
    std::shared_ptr<const ResourceSelection> snapshot() const { return std::atomic_load(&selection); }
    EngineText text(std::string_view value) const { return {stringInit, stringRelease, value}; }

    std::string root;
    auth::Session& authentication;
    ResourceStack* stacks = nullptr;
    uintptr_t initialBuild = 0, rebuild = 0, append = 0, factory = 0;
    uintptr_t stringInit = 0, stringRelease = 0, discover = 0, uuidParse = 0;
    uintptr_t directoryLoad = 0, selectionRead = 0, jsonParse = 0;
    uintptr_t memoryCtor = 0, memoryDestroy = 0;
    uintptr_t selectionReturn = 0, jsonReturn = 0;
    void* initialOriginal = nullptr;
    void* rebuildOriginal = nullptr;
    void* directoryOriginal = nullptr;
    void* selectionOriginal = nullptr;
    void* jsonOriginal = nullptr;
private:
    std::shared_ptr<const ResourceSelection> selection;
};

}
