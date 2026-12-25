#pragma once

#include "EngineTypes.h"
#include "HookManager.h"
#include "Signatures.h"
#include "GameClient.h"
#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace infinite::game {

// Revisions fence work across real engine lifecycle events, including reused objects.
class WorldSession {
public:
    void install(Signatures& signatures, HookManager& hooks);
    void installIdentity(Signatures& signatures, HookManager& hooks, GameClient& clients);
    uint64_t revision() const { return serial.load(std::memory_order_acquire); }
    bool ready() const { return installed.load(std::memory_order_acquire); }
    bool identityReady() const { return identityInstalled.load(std::memory_order_acquire); }
    void changed();
    void requireRevision(uint64_t expected) const;
    bool matchesConnection(uint64_t revision, const void* connection);
    std::optional<uint64_t> connectionGeneration(uint64_t revision);
    std::function<void(uint64_t, uint32_t, std::string_view, const void*, size_t)> receivedBody;
    std::function<bool(uint64_t, const void*, std::string&)> takeSyntheticPacket;
    void received(std::string_view packet, void* connection);
    uintptr_t open(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
        uintptr_t, uintptr_t, uintptr_t, uintptr_t);
    uintptr_t identify(uintptr_t level, uintptr_t identity);
    int receive(void* connection, EngineString& packet, void* sender, uint64_t context);
    EngineString path(uintptr_t id);
    struct Snapshot {
        std::string worldId;
        int dimension;
        uint64_t generation;
        void* player;
    };
    bool needsPublish() const { return pendingReady.load(std::memory_order_acquire); }
    void publish(void* game);
    std::optional<Snapshot> snapshot(void* game);

private:
    using Time = std::chrono::steady_clock::time_point;
    struct Tokens { void* actor = nullptr; void* level = nullptr; };
    struct Identity {
        std::string id, path;
        int kind = -1;
        void* level = nullptr;
        void* connection = nullptr;
        uint64_t connectionGeneration = 0;
    };
    struct Launch {
        Identity identity;
        Tokens before;
        Time created;
        bool finished = false, started = false;
        std::array<void*, 4> levels{};
    };
    bool pending(Time now);
    void syncPendingReady();
    std::optional<Snapshot> resolveSnapshot(void* game, bool throwOnRevisionChange);
    std::optional<Identity> controllerIdentity() const;
    std::optional<Tokens> beforeLaunch() const;
    uintptr_t begin(uintptr_t id, uintptr_t options);
    void finish(uint64_t launch, bool success);
    std::atomic<uint64_t> serial{1};
    std::atomic<bool> installed{false};
    std::atomic<bool> identityInstalled{false};
    std::atomic<bool> pendingReady{false};
    GameClient* clients = nullptr;
    uintptr_t actorLevel = 0, actorDimension = 0, dimensionId = 0;
    uintptr_t controller = 0, controllerGuard = 0, gameContext = 0;
    uint32_t setterInstruction = 0;
    void* pathOriginal = nullptr;
    std::mutex identityState;
    uint64_t launchNumber = 0;
    std::optional<Launch> launching;
    std::optional<Identity> active;
    void* openOriginal = nullptr;
    void* identityOriginal = nullptr;
    void* receiveOriginal = nullptr;
    uintptr_t stringInit = 0;
    uintptr_t stringRelease = 0;
};

}
