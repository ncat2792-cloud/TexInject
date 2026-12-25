#include "InventoryTransactionPort.h"
#include "InventoryReader.h"
#include "generated/Layout.h"
#include "platform/net/InventoryWindowMessages.h"

namespace infinite::game {

void InventoryTransactionPort::stagePlayerSync(void* player, uint64_t revision,
    const InventoryTransactions::Transfer& transfer, uint8_t destinationWindow) {
    StagedSync next{
        .world = revision,
        .kind = transfer.kind,
        .sourceSlot = transfer.source.position.slot,
        .destinationSlot = transfer.destination.position.slot,
        .destinationWindow = destinationWindow,
        .destinationOccupied = transfer.destination.count != 0,
        .slotContext = {},
        .sourceItem = {},
        .destinationItem = {},
    };
    const bool liveSource = reader.serializePlayerSlot(player, next.sourceSlot, next.slotContext, next.sourceItem);
    const bool liveDest = destinationWindow == 0 &&
        reader.serializePlayerSlot(player, next.destinationSlot, next.slotContext, next.destinationItem);
    std::lock_guard lock(windowMutex);
    if (wireCache.world == revision) {
        if (next.slotContext.empty()) next.slotContext = wireCache.slotContext;
        if (!liveSource) next.sourceItem = wireCache.slots[next.sourceSlot];
        if (destinationWindow == 0 && !liveDest) next.destinationItem = wireCache.slots[next.destinationSlot];
    }
    if (!next.slotContext.empty() && !next.sourceItem.empty() &&
        (destinationWindow != 0 ? !next.destinationOccupied : (!next.destinationOccupied || !next.destinationItem.empty()))) {
        stagedSync = std::move(next);
    } else {
        stagedSync.reset();
    }
}

void InventoryTransactionPort::enqueuePlayerSync(uint64_t revision, const void* connection,
    const InventoryTransactions::SlotPair& confirmed) {
    std::lock_guard lock(windowMutex);
    if (!stagedSync || stagedSync->world != revision ||
        stagedSync->sourceSlot != confirmed.source.position.slot ||
        stagedSync->destinationSlot != confirmed.destination.position.slot) {
        stagedSync.reset();
        return;
    }
    const StagedSync staged = std::move(*stagedSync);
    stagedSync.reset();
    const std::string_view sourceTemplate = staged.kind == InventoryTransactions::Transfer::Kind::Swap
        ? staged.destinationItem : staged.sourceItem;
    const std::string_view destTemplate = staged.kind == InventoryTransactions::Transfer::Kind::Move &&
        staged.destinationOccupied ? staged.destinationItem : staged.sourceItem;
    const std::optional<std::string> sourcePacket = net::buildPatchedPlayerSlotPacket(
        staged.sourceSlot, staged.slotContext, sourceTemplate, confirmed.source.count, confirmed.source.stackId);
    const std::optional<std::string> destPacket = staged.destinationWindow != 0
        ? net::buildPatchedContainerSlotPacket(staged.destinationWindow, staged.destinationSlot, staged.slotContext,
            destTemplate, confirmed.destination.count, confirmed.destination.stackId)
        : net::buildPatchedPlayerSlotPacket(staged.destinationSlot, staged.slotContext,
            destTemplate, confirmed.destination.count, confirmed.destination.stackId);
    if (!sourcePacket || !destPacket) return;
    if (wireCache.world == revision) {
        std::string ignoredContext;
        net::extractPlayerSlotParts(std::string_view(*sourcePacket).substr(1), staged.sourceSlot, ignoredContext,
            wireCache.slots[staged.sourceSlot]);
        if (staged.destinationWindow == 0) {
            net::extractPlayerSlotParts(std::string_view(*destPacket).substr(1), staged.destinationSlot, ignoredContext,
                wireCache.slots[staged.destinationSlot]);
        }
        if (wireCache.slotContext.empty()) wireCache.slotContext = staged.slotContext;
    }
    syntheticQueue.push_back({revision, connection, *sourcePacket});
    syntheticQueue.push_back({revision, connection, *destPacket});
}

void InventoryTransactionPort::reconcileContainer(void* player, uint64_t revision,
    const InventoryTransactions::Readback& readback, const InventoryTransactions::SlotPair& expected) {
    using Transactions = InventoryTransactions;
    const std::optional<Container> chest = container(revision);
    if (!chest || !belongsTo(expected, *chest)) return;
    std::optional<Transactions::SlotPair> actual;
    const bool visited = visitContainer(player, revision, *chest, [&](const ContainerReader::Borrowed& model) {
        const auto read = [&](Transactions::Position position) {
            if (position.container == Transactions::Position::playerInventory) return reader.transactionSlot(player, position);
            return reader.transactionStack(model.slot(position.slot), position);
        };
        const std::optional<Transactions::Slot> source = read(expected.source.position);
        const std::optional<Transactions::Slot> destination = read(expected.destination.position);
        if (source && destination) actual = Transactions::SlotPair{*source, *destination};
    });
    if (visited && actual) transactions.reconcile(readback.ticket, *actual, Transactions::Clock::now());
}

void InventoryTransactionPort::dispatchTransfer(void* player, uint64_t revision,
    const InventoryTransactions::Transfer& transfer, const InventoryTransactions::Submission& submit,
    const std::function<bool()>& current) {
    using Transactions = InventoryTransactions;
    const std::optional<Container> chest = container(revision);
    const bool playerSlots = transfer.source.position.container == Transactions::Position::playerInventory &&
        transfer.destination.position.container == Transactions::Position::playerInventory;
    if (!chest) {
        if (!playerSlots || !windowReady) {
            submit.refuse("container_closed");
            return;
        }
        const std::string_view error = reader.transferError(player, transfer);
        if (!error.empty()) {
            submit.refuse(std::string(error));
            return;
        }
        stagePlayerSync(player, revision, transfer);
        native.submit(transfer, submit, current);
        return;
    }
    if (submit.identity().owner != Transactions::Owner::ChestPager &&
        submit.identity().owner != Transactions::Owner::Building) {
        submit.refuse("manual_container_open");
        return;
    }
    if (!belongsTo({transfer.source, transfer.destination}, *chest)) {
        submit.refuse("container_changed");
        return;
    }
    const bool visited = visitContainer(player, revision, *chest, [&](const ContainerReader::Borrowed& model) {
        if (reader.itemId(model.cursorStack())) {
            submit.refuse("cursor_occupied");
            return;
        }
        void* component = reader.inventoryComponent(player);
        void* inventory = field<void*>(component, abi::InventoryRead_containerOffset);
        const auto stack = [&](Transactions::Position position) {
            if (position.container == Transactions::Position::playerInventory) return reader.slot(inventory, position.slot);
            return model.slot(position.slot);
        };
        const std::string_view error = reader.transferError(stack(transfer.source.position), stack(transfer.destination.position), transfer);
        if (!error.empty()) {
            submit.refuse(std::string(error));
            return;
        }
        if (transfer.source.position.container == Transactions::Position::playerInventory &&
            transfer.destination.position.container != Transactions::Position::playerInventory) {
            stagePlayerSync(player, revision, transfer, chest->window);
        }
        native.submit(transfer, submit, [&] { return current() && container(revision) == chest; });
    });
    if (!visited) submit.refuse("container_model_unavailable");
}

}
