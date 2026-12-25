#include "ChestPagerFeature.h"
#include <cassert>

namespace infinite::game {
namespace {
constexpr InventoryTransactions::Owner owner = InventoryTransactions::Owner::ChestPager;
}

void ChestPagerFeature::stop(InventoryTransactions& transactions) {
    intent.reset();
    preloading = false;
    if (pending) {
        assert(!moves.empty());
        moves.resize(1);
        outcome = "cancelling";
        transactions.cancel(*pending);
    } else {
        moves.clear();
        transactions.release(owner);
        if (outcome == "queued" || outcome == "cancelling") outcome = "cancelled";
        if (outcome == "waiting") outcome = "cancelled";
        publish();
    }
}

void ChestPagerFeature::collect(InventoryTransactions& transactions) {
    if (!pending) return;
    const std::optional<Transactions::Result> result = transactions.takeResult(*pending);
    if (!result) return;
    pending.reset();
    if (result->state == Transactions::State::Confirmed) {
        ++acknowledged;
        assert(!moves.empty() || outcome == "cancelling");
        if (!moves.empty()) {
            moved += moves.front().count;
            event("transferSettled");
            applied(moves.front());
            moves.pop_front();
        }
        if (moves.empty() && outcome != "cancelling") outcome = "complete";
        else if (outcome == "cancelling") outcome = "cancelled";
    } else {
        moves.clear();
        error = result->error;
        switch (result->state) {
        case Transactions::State::Cancelled: outcome = "cancelled"; break;
        case Transactions::State::Ambiguous: outcome = "indeterminate"; break;
        case Transactions::State::Rejected: outcome = "rejected"; break;
        case Transactions::State::NotSubmitted: case Transactions::State::Fenced: outcome = "failed"; break;
        default: assert(false);
        }
    }
    if (moves.empty()) transactions.release(owner);
    publish();
}

ChestPagerFeature::Transactions::Slot ChestPagerFeature::slot(chest::Address address, const chest::Stock& item,
    uint64_t opening) {
    uint64_t container = opening;
    if (address.page == -1) container = Transactions::Position::playerInventory;
    return {{container, address.slot}, item.networkId, item.count};
}

void ChestPagerFeature::advance(InventoryTransactions& transactions) {
    if (pending || moves.empty()) return;
    assert(scope && container && active >= 0 && !contents.empty() && !backpack.empty());
    if (!matchesPlan()) {
        moves.clear();
        outcome = "failed";
        error = "container_contents_changed";
        transactions.release(owner);
        return;
    }
    if (!transactions.acquire(*scope, owner)) return;
    const chest::Move& move = moves.front();
    const auto item = [&](chest::Address address) -> const chest::Stock& {
        if (address.page == -1) return backpack.at(address.slot);
        assert(address.page == active);
        return contents.at(address.slot);
    };
    Transactions::Transfer::Kind kind = Transactions::Transfer::Kind::Move;
    uint16_t quantity = move.count;
    if (move.swap) { kind = Transactions::Transfer::Kind::Swap; quantity = 0; }
    const Transactions::Transfer transfer{kind, slot(move.source, item(move.source), container->opening),
        slot(move.destination, item(move.destination), container->opening), quantity};
    const Transactions::EnqueueResult queued = transactions.enqueue(*scope, owner, transfer,
        Transactions::Clock::now() + std::chrono::seconds(2));
    if (queued.admission == Transactions::Admission::Queued) {
        pending = queued.ticket;
        outcome = "waiting";
        return;
    }
    moves.clear();
    outcome = "failed";
    error = "inventory_request_not_accepted";
    transactions.release(owner);
}

}
