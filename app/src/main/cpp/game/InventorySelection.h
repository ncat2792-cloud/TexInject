#pragma once

#include "WorldSession.h"
#include "platform/auth/Session.h"
#include <array>

namespace infinite::game {

class InventorySelection {
public:
    struct Targets { uintptr_t dispatch, inventory, hotbar; };
    struct Snapshot {
        uint64_t world;
        uint64_t change;
        int32_t slot;
        bool enabled;
        bool operator==(const Snapshot&) const = default;
    };

    InventorySelection(WorldSession& worlds, auth::Session& session) : worlds(worlds), session(session) {}
    static Targets resolve(Signatures& signatures);
    void install(Signatures& signatures, HookManager& hooks);
    bool ready() const { return installed; }
    void setEnabled(bool enabled);
    Snapshot snapshot() const;
    bool playerInventoryOpen(uint64_t revision) const;
    Json events(std::string_view type, std::string_view worldRevision, std::string_view cursor);
    void receive(uint64_t revision, uint32_t packet, std::string_view body);
    std::string serverError() const;
    void observe(uint32_t event, const void* factory);
    void refilled(uint64_t revision, uint16_t from, uint16_t to, uint16_t count);
    void hotbarSelected(uint64_t revision, uint8_t from, uint8_t to, bool manual);

private:
    enum class Stage { Opened, Closed, SlotClicked, Replaced, SlotUpdated, Refilled, Selected };
    struct Event {
        Stage stage;
        int32_t slot = -1, runtimeId = 0;
        uint32_t count = 0, aux = 0;
        int32_t previousSlot = -1;
        bool manual = false;
    };
    static constexpr size_t historyLimit = 32;
    struct History {
        uint64_t sequence = 0;
        std::array<Event, historyLimit> rows{};
        void record(Event event);
    };
    void startWorld(uint64_t revision);

    WorldSession& worlds;
    auth::Session& session;
    Targets targets{};
    std::atomic<bool> installed{false};
    mutable std::mutex mutex;
    uint64_t historyWorld = 0;
    bool inventoryOpen = false;
    History ui, server, refill, hotbar;
    std::string wireError;
    bool enabled = false;
    uint64_t world = 0, change = 0;
    int32_t slot = -1;
};

}
