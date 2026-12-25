#pragma once

#include "NativeInventoryRequest.h"
#include "ContainerReader.h"
#include "services/InventoryWindow.h"
#include <deque>
#include <string_view>

namespace infinite::game {

class GameClient;
class InventoryReader;
class InventorySelection;
class WorldSession;

class InventoryTransactionPort {
public:
    InventoryTransactionPort(WorldSession& worlds, GameClient& clients, const InventoryReader& reader,
        const InventorySelection& selection, InventoryTransactions& transactions)
        : worlds(worlds), clients(clients), reader(reader), selection(selection), transactions(transactions) {
        native.presentation = [this](uint8_t id, const void* player) { return present(id, player); };
    }

    void receive(uint64_t revision, const void* connection, uint32_t packet, std::string_view body);
    bool takeSyntheticPacket(uint64_t revision, const void* connection, std::string& out);
    void observe(void* game, const std::function<bool()>& admitted);
    bool manualWindowOpen(uint64_t revision) const;
    bool selectionAllowed(uint64_t revision) const;
    struct Container {
        uint64_t opening;
        uint8_t window;
        uint16_t capacity;
        std::array<int32_t, 3> position;
        bool operator==(const Container&) const = default;
    };
    std::optional<Container> container(uint64_t revision) const;
    struct AnvilWindow {
        uint64_t opening;
        uint8_t window;
        std::array<int32_t, 3> position;
        bool operator==(const AnvilWindow&) const = default;
    };
    enum class AnvilInputState : uint8_t { None, Pending, Accepted, Rejected };
    std::optional<AnvilWindow> anvil(uint64_t revision) const;
    bool sendAnvilInput(void* player, uint64_t revision, uint16_t sourceSlot, uint8_t count, int32_t stackId);
    AnvilInputState anvilInputState(uint64_t revision) const;
    void clearAnvilInput();
    void clearAnvilWindow(uint64_t revision);
    void clearChestWindow(uint64_t revision);
    std::optional<uint8_t> containerWindow(uint64_t revision) const;
    bool visitContainer(void* player, uint64_t revision, const Container& expected,
        const std::function<void(const ContainerReader::Borrowed&)>& visitor);
    ContainerReader containers;
    NativeInventoryRequest native;

private:
    void reconcile(void* player, uint64_t revision);
    void reconcileContainer(void* player, uint64_t revision, const InventoryTransactions::Readback& readback,
        const InventoryTransactions::SlotPair& expected);
    void dispatch(void* player, uint64_t revision, const std::function<bool()>& admitted);
    bool present(uint8_t id, const void* player);
    void updateWindow(void* player, InventoryTransactions::Session scope, bool admitted);
    void receiveWindow(uint32_t packet, std::string_view body);
    void receiveResponse(InventoryTransactions::Session scope, const void* connection, std::string_view body);
    void stagePlayerSync(void* player, uint64_t revision, const InventoryTransactions::Transfer& transfer,
        uint8_t destinationWindow = 0);
    void enqueuePlayerSync(uint64_t revision, const void* connection, const InventoryTransactions::SlotPair& confirmed);
    void dispatchTransfer(void* player, uint64_t revision, const InventoryTransactions::Transfer& transfer,
        const InventoryTransactions::Submission& submit, const std::function<bool()>& current);
    bool belongsTo(const InventoryTransactions::SlotPair& slots, const Container& chest) const;
    WorldSession& worlds;
    GameClient& clients;
    const InventoryReader& reader;
    const InventorySelection& selection;
    InventoryTransactions& transactions;
    std::optional<InventoryTransactions::Session> observedSession;
    mutable std::mutex windowMutex;
    InventoryWindow window;
    uint64_t windowWorld = 0;
    const void* windowPlayer = nullptr;
    bool windowReady = false;
    std::optional<uint8_t> foreignWindow;
    std::optional<Container> openContainer;
    std::optional<AnvilWindow> openAnvil;
    struct PendingAnvilInput {
        uint64_t world = 0;
        int32_t requestId = 0;
        uint16_t sourceSlot = 0;
        uint8_t windowId = 0;
        AnvilInputState state = AnvilInputState::None;
        std::string slotContext;
        std::string sourceItem;
    };
    std::optional<PendingAnvilInput> pendingAnvil;
    uint64_t openingSequence = 0;
    struct PlayerWireCache {
        uint64_t world = 0;
        std::string slotContext;
        std::array<std::string, InventoryTransactions::Position::playerSlots> slots{};
    } wireCache;
    struct StagedSync {
        uint64_t world = 0;
        InventoryTransactions::Transfer::Kind kind = InventoryTransactions::Transfer::Kind::Move;
        uint16_t sourceSlot = 0, destinationSlot = 0;
        uint8_t destinationWindow = 0;
        bool destinationOccupied = false;
        std::string slotContext, sourceItem, destinationItem;
    };
    std::optional<StagedSync> stagedSync;
    struct SyntheticPacket {
        uint64_t world = 0;
        const void* connection = nullptr;
        std::string bytes;
    };
    std::deque<SyntheticPacket> syntheticQueue;
};

}
