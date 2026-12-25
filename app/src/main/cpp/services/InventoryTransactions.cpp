#include "InventoryTransactions.h"

#include <cassert>
#include <limits>

namespace infinite {
namespace {
using Transactions = InventoryTransactions;

constexpr uint16_t hotbarSlots = Transactions::Position::hotbarSlots;
constexpr uint16_t playerSlots = Transactions::Position::playerSlots;
constexpr std::chrono::seconds responseTimeout{8};
constexpr std::chrono::milliseconds selectionTimeout{750};

bool validStack(const Transactions::Slot& slot) {
    if (slot.count > UINT8_MAX) return false;
    if (slot.count == 0) return slot.stackId == 0;
    return slot.stackId > 0;
}

bool validSlot(const Transactions::Slot& slot) {
    if (slot.position.container == Transactions::Position::playerInventory && slot.position.slot >= playerSlots)
        return false;
    return validStack(slot);
}

bool dispatches(const Transactions::Operation& operation, Transactions::DispatchKind kind) {
    if (kind == Transactions::DispatchKind::Any) return true;
    const bool selection = std::holds_alternative<Transactions::Select>(operation);
    return selection == (kind == Transactions::DispatchKind::Selection);
}

bool validOperation(const Transactions::Operation& operation) {
    const Transactions::Select* select = std::get_if<Transactions::Select>(&operation);
    if (select) return select->hotbarSlot < hotbarSlots;

    const Transactions::Transfer& transfer = std::get<Transactions::Transfer>(operation);
    const Transactions::Slot& source = transfer.source;
    const Transactions::Slot& destination = transfer.destination;
    if (transfer.quantity > UINT8_MAX) return false;
    if (!validSlot(source) || !validSlot(destination) || source.count == 0 ||
        source.position == destination.position || source.stackId == destination.stackId) return false;

    switch (transfer.kind) {
    case Transactions::Transfer::Kind::WholeMove:
        return source.position.container == Transactions::Position::playerInventory &&
            destination.position.container == Transactions::Position::playerInventory &&
            source.position.slot >= hotbarSlots && destination.position.slot < hotbarSlots &&
            destination.count == 0 && transfer.quantity == source.count;
    case Transactions::Transfer::Kind::Move:
        return transfer.quantity > 0 && transfer.quantity <= source.count &&
            transfer.quantity <= std::numeric_limits<uint16_t>::max() - destination.count;
    case Transactions::Transfer::Kind::Swap:
        return destination.count > 0 && transfer.quantity == 0;
    case Transactions::Transfer::Kind::Refill:
        return source.position.container == Transactions::Position::playerInventory &&
            destination.position.container == Transactions::Position::playerInventory &&
            source.position.slot >= hotbarSlots && destination.position.slot < hotbarSlots &&
            destination.count == 0 && transfer.quantity == source.count;
    }
    std::terminate();
}

bool matches(const Transactions::Operation& operation, const Transactions::Evidence& evidence) {
    const Transactions::Transfer& transfer = std::get<Transactions::Transfer>(operation);
    const Transactions::SlotPair* confirmed = std::get_if<Transactions::SlotPair>(&evidence);
    if (!confirmed || confirmed->source.position != transfer.source.position ||
        confirmed->destination.position != transfer.destination.position ||
        !validStack(confirmed->source) || !validStack(confirmed->destination) ||
        confirmed->source.stackId == confirmed->destination.stackId) return false;

    if (transfer.kind == Transactions::Transfer::Kind::Swap) {
        return confirmed->source.count == transfer.destination.count &&
            confirmed->destination.count == transfer.source.count &&
            confirmed->source.stackId != transfer.source.stackId &&
            confirmed->destination.stackId != transfer.destination.stackId;
    }
    const int sourceCount = transfer.source.count - transfer.quantity;
    const int destinationCount = transfer.destination.count + transfer.quantity;
    return confirmed->source.count == sourceCount && confirmed->destination.count == destinationCount;
}
}

void InventoryTransactions::observeSession(Session current) {
    assert(current.world != 0);
    assert(current.connection != 0);
    std::lock_guard lock(mutex);
    if (session != current) {
        cancelUnconfirmed();
        if (!session || session->connection != current.connection) {
            usedReceipts.clear();
            uncertainStacks.clear();
        }
        uncertainSelection.reset();
        lease.reset();
        session = current;
    }
    observing = true;
}

InventoryTransactions::EnqueueResult InventoryTransactions::enqueue(
    Session expected, Owner owner, const Operation& operation, std::optional<Time> deadline) {
    if (!validOperation(operation)) return {Admission::Invalid, std::nullopt};

    std::lock_guard lock(mutex);
    if (!observing || session != expected) return {Admission::Unavailable, std::nullopt};
    if (lease && *lease != owner) return {Admission::Busy, std::nullopt};
    if (requests.contains(owner)) return {Admission::Busy, std::nullopt};
    if (fenced(operation)) return {Admission::Fenced, std::nullopt};
    const Ticket ticket{owner, ++sequence};
    requests.emplace(owner, Request{ticket, operation, State::Queued, std::nullopt, {}, deadline});
    return {Admission::Queued, ticket};
}

bool InventoryTransactions::acquire(Session expected, Owner owner) {
    std::lock_guard lock(mutex);
    if (!observing || session != expected) return false;
    if (lease) return *lease == owner;
    for (const std::pair<const Owner, Request>& entry : requests) {
        const State state = entry.second.state;
        if (state == State::Queued || state == State::Preparing || state == State::WaitingForAck ||
            state == State::WaitingForReadback) return false;
    }
    lease = owner;
    return true;
}

void InventoryTransactions::release(Owner owner) {
    std::lock_guard lock(mutex);
    if (lease == owner) lease.reset();
}

std::optional<InventoryTransactions::State> InventoryTransactions::state(Ticket ticket) const {
    std::lock_guard lock(mutex);
    const std::map<Owner, Request>::const_iterator found = requests.find(ticket.owner);
    if (found == requests.end() || found->second.ticket != ticket) return std::nullopt;
    return found->second.state;
}

std::optional<InventoryTransactions::Result> InventoryTransactions::takeResult(Ticket ticket) {
    std::lock_guard lock(mutex);
    const std::map<Owner, Request>::iterator found = requests.find(ticket.owner);
    if (found == requests.end() || found->second.ticket != ticket) return std::nullopt;
    const Request& request = found->second;
    if (request.state == State::Queued || request.state == State::Preparing || request.state == State::WaitingForAck ||
        request.state == State::WaitingForReadback)
        return std::nullopt;
    const Result result{request.state, request.evidence, request.error};
    requests.erase(found);
    return result;
}

void InventoryTransactions::cancel(Ticket ticket) {
    std::lock_guard lock(mutex);
    const std::map<Owner, Request>::iterator found = requests.find(ticket.owner);
    if (found == requests.end() || found->second.ticket != ticket) return;
    if (found->second.state == State::Queued) found->second.state = State::Cancelled;
    if (found->second.state == State::Preparing) finish(State::Cancelled);
}

void InventoryTransactions::tick(Time now, const Dispatch& dispatch, DispatchKind kind) noexcept {
    std::unique_lock lock(mutex);
    expire(now);
    if (active || dispatching || !observing || !dispatch) return;

    std::map<Owner, Request>::iterator first = requests.end();
    for (std::map<Owner, Request>::iterator current = requests.begin(); current != requests.end(); ++current) {
        if (current->second.state != State::Queued) continue;
        if (first == requests.end() || current->second.ticket.sequence < first->second.ticket.sequence) first = current;
    }
    if (first == requests.end()) return;
    if (!dispatches(first->second.operation, kind)) return;

    Request& next = first->second;
    if (fenced(next.operation)) {
        next.state = State::Fenced;
        return;
    }
    active = next.ticket.owner;
    next.state = State::Preparing;
    const Submission submission(*this, next.ticket);
    const Operation operation = next.operation;
    dispatching = true;
    lock.unlock();
    dispatch(operation, submission);
    lock.lock();
    dispatching = false;
    if (active && !waiting) finish(State::NotSubmitted);
}

bool InventoryTransactions::Submission::arm(Receipt receipt, Time now) const {
    return transactions.arm(ticket, receipt, now);
}

void InventoryTransactions::Submission::refuse(std::string error) const {
    transactions.refuse(ticket, std::move(error));
}

bool InventoryTransactions::Submission::beginSelection(Time now) const {
    return transactions.beginSelection(ticket, now);
}

bool InventoryTransactions::beginSelection(Ticket ticket, Time now) {
    std::lock_guard lock(mutex);
    if (!active || *active != ticket.owner || waiting) return false;
    Request& request = requests.at(*active);
    if (request.ticket != ticket) return false;
    assert(dispatching && request.state == State::Preparing && std::holds_alternative<Select>(request.operation));
    const Select expected = std::get<Select>(request.operation);
    waiting = PendingResponse{std::nullopt, now + selectionTimeout, expected};
    request.state = State::WaitingForReadback;
    return true;
}

void InventoryTransactions::refuse(Ticket ticket, std::string error) {
    std::lock_guard lock(mutex);
    if (!active || *active != ticket.owner) return;
    Request& request = requests.at(*active);
    if (request.ticket != ticket || waiting) return;
    assert(dispatching && request.state == State::Preparing && !error.empty());
    request.error = std::move(error);
    finish(State::NotSubmitted);
}

bool InventoryTransactions::arm(Ticket ticket, Receipt receipt, Time now) {
    std::lock_guard lock(mutex);
    if (!active || *active != ticket.owner || waiting) return false;
    Request& request = requests.at(*active);
    if (request.ticket != ticket) return false;
    assert(dispatching && request.state == State::Preparing);
    assert(receipt.id < 0);
    assert(std::holds_alternative<Transfer>(request.operation));
    if (!usedReceipts.insert(receipt).second) return false;
    waiting = PendingResponse{receipt, now + responseTimeout, std::nullopt};
    request.state = State::WaitingForAck;
    return true;
}

std::optional<InventoryTransactions::PendingStackRequest> InventoryTransactions::pendingStackRequest(Session expected) const {
    std::lock_guard lock(mutex);
    if (session != expected || !waiting || waiting->evidence || !waiting->receipt)
        return std::nullopt;
    const Transfer& transfer = std::get<Transfer>(requests.at(*active).operation);
    return PendingStackRequest{*waiting->receipt, {transfer.source, transfer.destination}};
}

void InventoryTransactions::acknowledge(const Acknowledgement& acknowledgement, Time now) {
    std::lock_guard lock(mutex);
    if (session != acknowledgement.session || !waiting || waiting->receipt != acknowledgement.receipt) return;
    expire(now);
    if (!waiting || waiting->evidence) return;

    if (acknowledgement.outcome == ServerOutcome::Rejected) {
        finish(State::Rejected);
        return;
    }
    Request& request = requests.at(*active);
    if (acknowledgement.outcome == ServerOutcome::Accepted && acknowledgement.evidence &&
        matches(request.operation, *acknowledgement.evidence)) {
        waiting->evidence = acknowledgement.evidence;
        request.state = State::WaitingForReadback;
        return;
    }
    finish(State::Ambiguous);
}

std::optional<InventoryTransactions::Readback> InventoryTransactions::pendingReadback() const {
    std::lock_guard lock(mutex);
    if (!waiting || !waiting->evidence) return std::nullopt;
    return Readback{requests.at(*active).ticket, *waiting->evidence};
}

void InventoryTransactions::reconcile(Ticket ticket, const Evidence& observed, Time now) {
    std::lock_guard lock(mutex);
    if (!waiting || !waiting->evidence || requests.at(*active).ticket != ticket) return;
    expire(now);
    if (waiting && *waiting->evidence == observed) finish(State::Confirmed, observed);
}

void InventoryTransactions::interruptSelection(Ticket ticket) {
    std::lock_guard lock(mutex);
    if (!active || requests.at(*active).ticket != ticket) return;
    assert(std::holds_alternative<Select>(requests.at(*active).operation));
    if (waiting) finish(State::Ambiguous);
    else finish(State::Cancelled);
}

void InventoryTransactions::selectionObserved(Ticket ticket, [[maybe_unused]] const Select& actual) {
    assert(actual.hotbarSlot < Position::hotbarSlots);
    std::lock_guard lock(mutex);
    if (uncertainSelection == ticket) uncertainSelection.reset();
}

void InventoryTransactions::observationLost(Session expected) {
    std::lock_guard lock(mutex);
    if (session != expected) return;
    observing = false;
    cancelUnconfirmed();
}

bool InventoryTransactions::hasWork(Session expected, DispatchKind kind) const {
    std::lock_guard lock(mutex);
    if (session != expected) return false;
    if (kind == DispatchKind::Any && lease) return true;
    const Request* first = nullptr;
    for (const std::pair<const Owner, Request>& entry : requests) {
        const State state = entry.second.state;
        if (state != State::Queued && state != State::Preparing && state != State::WaitingForAck &&
            state != State::WaitingForReadback) continue;
        if (kind == DispatchKind::Any) return true;
        if (!first || entry.second.ticket.sequence < first->ticket.sequence) first = &entry.second;
    }
    return first && dispatches(first->operation, kind);
}

std::set<int32_t> InventoryTransactions::stackFences() const {
    std::lock_guard lock(mutex);
    return uncertainStacks;
}

bool InventoryTransactions::fenced(const Operation& operation) const {
    const Transfer* transfer = std::get_if<Transfer>(&operation);
    if (!transfer) return uncertainSelection.has_value();
    if (transfer->kind == Transfer::Kind::Refill && uncertainSelection) return true;
    return uncertainStacks.contains(transfer->source.stackId) || uncertainStacks.contains(transfer->destination.stackId);
}

void InventoryTransactions::fenceStacks(const Slot& source, const Slot& destination) {
    if (source.count > 0) uncertainStacks.insert(source.stackId);
    if (destination.count > 0) uncertainStacks.insert(destination.stackId);
}

void InventoryTransactions::finish(State state, const std::optional<Evidence>& evidence) {
    assert(active);
    Request& request = requests.at(*active);
    if (state == State::Ambiguous || state == State::Rejected) {
        assert(waiting);
        const Transfer* transfer = std::get_if<Transfer>(&request.operation);
        if (transfer) {
            fenceStacks(transfer->source, transfer->destination);
            if (waiting->evidence) {
                const SlotPair& accepted = std::get<SlotPair>(*waiting->evidence);
                fenceStacks(accepted.source, accepted.destination);
            }
        } else {
            uncertainSelection = request.ticket;
        }
    }
    request.state = state;
    request.evidence = evidence;
    waiting.reset();
    active.reset();
}

void InventoryTransactions::cancelUnconfirmed() {
    for (std::pair<const Owner, Request>& item : requests) {
        if (item.second.state == State::Queued) item.second.state = State::Cancelled;
    }
    if (waiting) finish(State::Ambiguous);
    if (active) finish(State::Cancelled);
}

void InventoryTransactions::expire(Time now) {
    if (waiting && now >= waiting->deadline) finish(State::Ambiguous);
    for (std::pair<const Owner, Request>& entry : requests) {
        Request& request = entry.second;
        if (request.state != State::Queued || !request.deadline || now < *request.deadline) continue;
        request.state = State::NotSubmitted;
        request.error = "game_tick_timeout";
    }
}

}
