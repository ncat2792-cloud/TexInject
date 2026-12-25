#include "InventoryTransactionPort.h"

#include "InventoryReader.h"
#include "InventorySelection.h"
#include "generated/Layout.h"
#include <new>
#include "WorldSession.h"
#include "platform/net/ItemStackResponse.h"
#include "platform/net/InventoryWindowMessages.h"
#include <cassert>

namespace infinite::game {
namespace {

using Transactions = InventoryTransactions;

bool playerInventory(Transactions::Position position) {
    return position.container == Transactions::Position::playerInventory;
}

net::StackAddress stackAddress(Transactions::Position position) {
    net::StackContainer container = net::StackContainer::Chest;
    if (playerInventory(position)) {
        container = net::StackContainer::Inventory;
        if (position.slot < Transactions::Position::hotbarSlots) container = net::StackContainer::Hotbar;
    }
    return {container, static_cast<uint8_t>(position.slot)};
}

Transactions::Slot responseSlot(Transactions::Position position, net::ItemStackResponse::Stack stack) {
    return {position, stack.id, stack.count};
}

}

void InventoryTransactionPort::receive(uint64_t revision, const void* connection, uint32_t packet, std::string_view body) {
    if (!worlds.matchesConnection(revision, connection)) return;
    const std::optional<uint64_t> generation = worlds.connectionGeneration(revision);
    if (!generation) return;
    const Transactions::Session scope{revision, *generation};
    if (packet != net::itemStackResponsePacket) {
        std::lock_guard lock(windowMutex);
        if (wireCache.world != revision) {
            wireCache = {revision, {}, {}};
            stagedSync.reset();
            syntheticQueue.clear();
        }
        if (windowWorld != revision && packet != net::inventoryContentPacket && packet != net::inventorySlotPacket)
            return;
        try { receiveWindow(packet, body); }
        catch (const Error& error) {
            if (error.code != "inventory_wire") throw;
            if (packet != net::inventorySlotPacket) {
                window.stop();
                openContainer.reset();
            }
        }
        return;
    }
    receiveResponse(scope, connection, body);
}

bool InventoryTransactionPort::takeSyntheticPacket(uint64_t revision, const void* connection, std::string& out) {
    std::lock_guard lock(windowMutex);
    while (!syntheticQueue.empty() && syntheticQueue.front().world != revision) syntheticQueue.pop_front();
    if (syntheticQueue.empty() || syntheticQueue.front().connection != connection) return false;
    out = std::move(syntheticQueue.front().bytes);
    syntheticQueue.pop_front();
    return true;
}

void InventoryTransactionPort::receiveResponse(Transactions::Session scope, const void* connection, std::string_view body) {
    {
        std::optional<PendingAnvilInput> anvilReq;
        {
            std::lock_guard lock(windowMutex);
            if (pendingAnvil && pendingAnvil->world == scope.world &&
                pendingAnvil->state == AnvilInputState::Pending) {
                anvilReq = pendingAnvil;
            }
        }
        if (anvilReq) {
            const net::StackContainer srcGroup = anvilReq->sourceSlot < Transactions::Position::hotbarSlots
                ? net::StackContainer::Hotbar : net::StackContainer::Inventory;
            try {
                const auto anvilResp = net::readItemStackResponse(body, anvilReq->requestId, {
                    net::StackAddress{srcGroup, static_cast<uint8_t>(anvilReq->sourceSlot)},
                    net::StackAddress{net::StackContainer::AnvilInput, 1U}
                });
                if (anvilResp && anvilResp->status != net::ItemStackResponse::Status::Uncertain) {
                    std::lock_guard lock(windowMutex);
                    if (pendingAnvil && pendingAnvil->requestId == anvilReq->requestId) {
                        const bool accepted = anvilResp->status == net::ItemStackResponse::Status::Accepted;
                        pendingAnvil->state = accepted ? AnvilInputState::Accepted : AnvilInputState::Rejected;
                        if (accepted && !pendingAnvil->slotContext.empty() && !pendingAnvil->sourceItem.empty()) {
                            const auto clearSrc = net::buildPatchedPlayerSlotPacket(
                                pendingAnvil->sourceSlot, pendingAnvil->slotContext, pendingAnvil->sourceItem, 0, 0);
                            const auto fillDst = net::buildPatchedContainerSlotPacket(
                                pendingAnvil->windowId, 0, pendingAnvil->slotContext, pendingAnvil->sourceItem,
                                anvilResp->stacks[1].count, anvilResp->stacks[1].id);
                            if (clearSrc && fillDst) {
                                syntheticQueue.push_back({scope.world, connection, *clearSrc});
                                syntheticQueue.push_back({scope.world, connection, *fillDst});
                            }
                        }
                    }
                    return;
                }
            } catch (const Error& error) {
                if (error.code != "inventory_wire") throw;
            }
        }
    }
    const std::optional<Transactions::PendingStackRequest> request = transactions.pendingStackRequest(scope);
    if (!request) return;
    const Transactions::Position source = request->slots.source.position;
    const Transactions::Position destination = request->slots.destination.position;
    if (!playerInventory(source) || !playerInventory(destination)) {
        const std::optional<Container> chest = container(scope.world);
        if (!chest || !belongsTo(request->slots, *chest)) return;
    }

    std::optional<net::ItemStackResponse> response;
    try {
        response = net::readItemStackResponse(body, request->receipt.id, {stackAddress(source), stackAddress(destination)});
    } catch (const Error& error) {
        if (error.code != "inventory_wire") throw;
        return;
    }
    if (!response || worlds.revision() != scope.world) return;
    Transactions::Acknowledgement ack{scope, request->receipt, Transactions::ServerOutcome::Uncertain, std::nullopt};
    switch (response->status) {
    case net::ItemStackResponse::Status::Accepted:
        ack.outcome = Transactions::ServerOutcome::Accepted;
        ack.evidence = Transactions::SlotPair{responseSlot(source, response->stacks[0]),
            responseSlot(destination, response->stacks[1])};
        break;
    case net::ItemStackResponse::Status::Rejected:
        ack.outcome = Transactions::ServerOutcome::Rejected;
        break;
    case net::ItemStackResponse::Status::Uncertain:
        break;
    }
    transactions.acknowledge(ack, Transactions::Clock::now());
    if (ack.outcome == Transactions::ServerOutcome::Accepted && ack.evidence && playerInventory(source)) {
        enqueuePlayerSync(scope.world, connection, std::get<Transactions::SlotPair>(*ack.evidence));
    } else if (ack.outcome != Transactions::ServerOutcome::Uncertain) {
        std::lock_guard lock(windowMutex);
        stagedSync.reset();
    }
}

void InventoryTransactionPort::receiveWindow(uint32_t packet, std::string_view body) {
    if (packet == net::containerOpenPacket) {
        const net::InventoryWindowOpen opened = net::readInventoryWindowOpen(body);
        if (!window.opened(opened.id, opened.playerInventory, Transactions::Clock::now())) {
            // Local player inventory (id 0, type 0xff) is tracked by InventorySelection UI events,
            // because Bedrock never sends ContainerClose(0) when the player closes their own inventory.
            if (!opened.playerInventory || opened.id != 0) foreignWindow = opened.id;
            openContainer.reset();
            openAnvil.reset();
            constexpr uint8_t anvilContainerType = 5;
            if (opened.type == abi::ContainerRead_chestType && opened.id != 0 && opened.id != UINT8_MAX)
                openContainer = Container{++openingSequence, opened.id, 0, opened.position};
            else if (opened.type == anvilContainerType && opened.id != 0 && opened.id != UINT8_MAX)
                openAnvil = AnvilWindow{++openingSequence, opened.id, opened.position};
            window.stop();
        }
    } else if (packet == net::containerClosePacket) {
        const uint8_t id = net::readInventoryWindowClose(body);
        if (foreignWindow == id) foreignWindow.reset();
        if (openContainer && openContainer->window == id) openContainer.reset();
        if (openAnvil && openAnvil->window == id) {
            openAnvil.reset();
            pendingAnvil.reset();
        }
        window.closed(id);
    } else if (packet == net::inventorySlotPacket) {
        uint16_t slot = 0;
        std::string itemBytes;
        if (net::capturePlayerInventorySlot(body, slot, itemBytes, wireCache.slotContext))
            wireCache.slots[slot] = std::move(itemBytes);
    } else {
        assert(packet == net::inventoryContentPacket);
        // Isolate player-inventory wire errors so unrelated NetEase 0x31 packets do not clear an open chest.
        try {
            if (net::capturePlayerInventoryContent(body, wireCache.slots, wireCache.slotContext))
                window.content();
        } catch (const Error& error) {
            if (error.code != "inventory_wire") throw;
            window.stop();
        }
        if (openContainer) {
            const std::optional<uint16_t> capacity = net::readContainerContent(body, openContainer->window);
            if (capacity) openContainer->capacity = *capacity;
        }
    }
}

std::optional<InventoryTransactionPort::Container> InventoryTransactionPort::container(uint64_t revision) const {
    std::lock_guard lock(windowMutex);
    if (windowWorld != revision || !openContainer || openContainer->capacity == 0) return std::nullopt;
    return openContainer;
}

std::optional<InventoryTransactionPort::AnvilWindow> InventoryTransactionPort::anvil(uint64_t revision) const {
    std::lock_guard lock(windowMutex);
    if (windowWorld != revision || !openAnvil) return std::nullopt;
    return openAnvil;
}

bool InventoryTransactionPort::sendAnvilInput(void* player, uint64_t revision, uint16_t sourceSlot, uint8_t count, int32_t stackId) {
    if (!native.hasSender()) return false;
    uint8_t windowId = 0;
    std::string slotContext, sourceItem;
    const bool liveSource = reader.serializePlayerSlot(player, sourceSlot, slotContext, sourceItem);
    {
        std::lock_guard lock(windowMutex);
        if (windowWorld != revision || !openAnvil) return false;
        windowId = openAnvil->window;
        if (wireCache.world == revision) {
            if (slotContext.empty()) slotContext = wireCache.slotContext;
            if (!liveSource && sourceSlot < wireCache.slots.size()) sourceItem = wireCache.slots[sourceSlot];
        }
    }
    int32_t requestId = 0;
    if (!native.submitAnvilInput(sourceSlot, count, stackId, requestId)) return false;
    std::lock_guard lock(windowMutex);
    pendingAnvil = PendingAnvilInput{revision, requestId, sourceSlot, windowId, AnvilInputState::Pending,
        std::move(slotContext), std::move(sourceItem)};
    return true;
}

InventoryTransactionPort::AnvilInputState InventoryTransactionPort::anvilInputState(uint64_t revision) const {
    std::lock_guard lock(windowMutex);
    if (!pendingAnvil || pendingAnvil->world != revision) return AnvilInputState::None;
    return pendingAnvil->state;
}

void InventoryTransactionPort::clearAnvilInput() {
    std::lock_guard lock(windowMutex);
    pendingAnvil.reset();
}

void InventoryTransactionPort::clearAnvilWindow(uint64_t revision) {
    std::lock_guard lock(windowMutex);
    if (windowWorld != revision) return;
    if (openAnvil && foreignWindow == openAnvil->window) foreignWindow.reset();
    openAnvil.reset();
    pendingAnvil.reset();
}

void InventoryTransactionPort::clearChestWindow(uint64_t revision) {
    std::lock_guard lock(windowMutex);
    if (windowWorld != revision) return;
    if (openContainer && foreignWindow == openContainer->window) foreignWindow.reset();
    openContainer.reset();
}

std::optional<uint8_t> InventoryTransactionPort::containerWindow(uint64_t revision) const {
    std::lock_guard lock(windowMutex);
    if (windowWorld != revision) return {};
    return foreignWindow;
}

bool InventoryTransactionPort::visitContainer(void* player, uint64_t revision, const Container& expected,
    const std::function<void(const ContainerReader::Borrowed&)>& visitor) {
    if (container(revision) != expected || !containers.ready()) return false;
    const bool visited = containers.visit(player, expected.opening, expected.window, expected.capacity, visitor);
    return visited && container(revision) == expected && worlds.revision() == revision;
}

bool InventoryTransactionPort::belongsTo(const Transactions::SlotPair& slots, const Container& chest) const {
    for (Transactions::Position position : {slots.source.position, slots.destination.position}) {
        if (!playerInventory(position) && (position.container != chest.opening || position.slot >= chest.capacity)) return false;
    }
    return true;
}

bool InventoryTransactionPort::present(uint8_t id, const void* player) {
    std::lock_guard lock(windowMutex);
    return windowWorld == worlds.revision() && windowPlayer == player && window.present(id);
}

bool InventoryTransactionPort::manualWindowOpen(uint64_t revision) const {
    if (selection.playerInventoryOpen(revision)) return true;
    std::lock_guard lock(windowMutex);
    return windowWorld == revision && foreignWindow.has_value();
}

bool InventoryTransactionPort::selectionAllowed(uint64_t revision) const {
    if (manualWindowOpen(revision)) return false;
    std::lock_guard lock(windowMutex);
    return windowWorld == revision && window.state() == InventoryWindow::Phase::Idle;
}

void InventoryTransactionPort::updateWindow(void* player, Transactions::Session scope, bool admitted) {
    InventoryWindow::Command command;
    uint8_t id = 0;
    {
        std::lock_guard lock(windowMutex);
        if (windowWorld != scope.world) {
            foreignWindow.reset();
            openContainer.reset();
            openAnvil.reset();
            pendingAnvil.reset();
            stagedSync.reset();
            syntheticQueue.clear();
            if (wireCache.world != scope.world) wireCache = {scope.world, {}, {}};
        }
        window.enter(scope);
        const bool chestReady = openContainer && openContainer->capacity != 0 && containers.ready();
        if (window.state() == InventoryWindow::Phase::Idle && admitted && (!foreignWindow || chestReady))
            transactions.observeSession(scope);
        admitted = admitted && !foreignWindow;
        windowWorld = scope.world;
        windowPlayer = player;
        command = window.advance(Transactions::Clock::now(),
            transactions.hasWork(scope, Transactions::DispatchKind::Transfer), admitted, native.hasSender());
        windowReady = window.ready();
        if (command == InventoryWindow::Command::Close) id = window.id();
        if (window.stopped() || window.state() == InventoryWindow::Phase::Fenced) transactions.observationLost(scope);
    }
    if (command == InventoryWindow::Command::Open && !native.open(player)) {
        std::lock_guard lock(windowMutex);
        window.openNotSent();
        transactions.observationLost(scope);
    }
    if (command == InventoryWindow::Command::Close) native.close(id);
}

void InventoryTransactionPort::observe(void* game, const std::function<bool()>& admitted) {
    const uint64_t revision = worlds.revision();
    const std::optional<uint64_t> connection = worlds.connectionGeneration(revision);
    void* player = nullptr;
    if (connection && reader.ready()) player = clients.player(clients.primary(game));
    if (!player) {
        if (observedSession) transactions.observationLost(*observedSession);
        {
            std::lock_guard lock(windowMutex);
            window.stop();
            windowReady = false;
        }
        observedSession.reset();
        containers.reset();
        return;
    }
    const Transactions::Session scope{revision, *connection};
    if (observedSession != scope) {
        transactions.observeSession(scope);
        observedSession = scope;
    }
    if (!admitted()) transactions.observationLost(scope);
    const bool allowed = admitted() && !selection.playerInventoryOpen(revision);
    updateWindow(player, scope, allowed);
    if (!container(revision)) containers.reset();
    reconcile(player, revision);
    dispatch(player, revision, admitted);
    if (windowReady && !transactions.hasWork(scope, Transactions::DispatchKind::Transfer))
        updateWindow(player, scope, allowed);
}

void InventoryTransactionPort::dispatch(void* player, uint64_t revision, const std::function<bool()>& admitted) {
    const Transactions::Time now = Transactions::Clock::now();
    const auto current = [&] {
        return admitted() && worlds.revision() == revision && !selection.playerInventoryOpen(revision);
    };
    const std::optional<Container> chest = container(revision);
    if ((!windowReady && !chest) || !native.hasSender() || !reader.inspectionReady() || !current()) {
        transactions.tick(now, {});
        return;
    }
    transactions.tick(now, [&](const Transactions::Operation& operation, const Transactions::Submission& submit) {
        const Transactions::Transfer* transfer = std::get_if<Transactions::Transfer>(&operation);
        assert(transfer);
        try {
            dispatchTransfer(player, revision, *transfer, submit, current);
        } catch (const Error& error) {
            if (error.code != "inventory_unavailable" && error.code != "inventory_wire" &&
                error.code != "inventory_allocation" && error.code != "inventory_request_id") throw;
            submit.refuse(error.code);
        } catch (const std::bad_alloc&) {
            submit.refuse("inventory_allocation");
        }
    }, Transactions::DispatchKind::Transfer);
}

void InventoryTransactionPort::reconcile(void* player, uint64_t revision) {
    const std::optional<Transactions::Readback> readback = transactions.pendingReadback();
    if (!readback) return;
    const Transactions::SlotPair* expected = std::get_if<Transactions::SlotPair>(&readback->expected);
    if (!expected) return;
    try {
        if (!playerInventory(expected->source.position) || !playerInventory(expected->destination.position)) {
            reconcileContainer(player, revision, *readback, *expected);
            return;
        }
        const std::optional<Transactions::Slot> source = reader.transactionSlot(player, expected->source.position);
        const std::optional<Transactions::Slot> destination = reader.transactionSlot(player, expected->destination.position);
        if (source && destination && worlds.revision() == revision)
            transactions.reconcile(readback->ticket, Transactions::SlotPair{*source, *destination}, Transactions::Clock::now());
    } catch (const Error& error) {
        if (error.code != "inventory_unavailable" && error.code != "inventory_wire") throw;
    }
}

}
