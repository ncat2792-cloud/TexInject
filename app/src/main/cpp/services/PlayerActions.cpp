#include "PlayerActions.h"
#include "InventoryTransactions.h"

#include <cassert>
#include <cmath>
#include <utility>

namespace infinite {
namespace {

bool valid(const PlayerActions::Request& request) {
    using Kind = PlayerActions::Kind;
    constexpr unsigned maxFrames = 600;
    constexpr uint8_t faceCount = 6;
    if (!request.world || !request.frames || request.frames > maxFrames || request.kind >= Kind::Count) return false;
    if (request.block && request.block->face >= faceCount) return false;
    if (request.targeting == PlayerActions::Targeting::ExplicitBlock) {
        if (!request.block || request.frames != 1 || (request.kind != Kind::Mine && request.kind != Kind::Place)) return false;
        if (request.kind == Kind::Place && !request.held) return false;
    }
    if (request.targeting == PlayerActions::Targeting::ExplicitEntity &&
        (!request.entity || request.frames != 1 || (request.kind != Kind::Attack && request.kind != Kind::Interact))) return false;
    if (request.held && request.held->slot >= InventoryTransactions::Position::hotbarSlots) return false;
    for (float coordinate : request.click)
        if (!std::isfinite(coordinate) || coordinate < 0 || coordinate > 1) return false;
    if (request.kind == Kind::Look)
        return std::isfinite(request.angles.pitch) && std::isfinite(request.angles.yaw) &&
            std::fabs(request.angles.pitch) <= 90.0f && std::fabs(request.angles.yaw) <= 36000.0f;
    if (request.kind == Kind::Move) return std::hypot(request.strafe, request.forward) <= 1.0f;
    return true;
}

}

bool PlayerActions::terminal(State state) {
    return state != State::Queued && state != State::Active;
}

PlayerActions::Result PlayerActions::Ticket::status() const {
    std::lock_guard lock(mutex);
    return result;
}

void PlayerActions::Ticket::cancel() {
    cancelled.store(true, std::memory_order_release);
}

PlayerActions::Handle PlayerActions::submit(Request request) {
    Handle ticket = std::make_shared<Ticket>();
    if (!valid(request)) {
        ticket->result = {State::Rejected, "player_action_argument"};
        return ticket;
    }
    std::lock_guard lock(mutex);
    if (active) {
        ticket->result = {State::Rejected, "player_action_busy"};
        return ticket;
    }
    active = std::make_shared<Work>(Work{std::move(request), ticket});
    return ticket;
}

void PlayerActions::cancelAll() {
    std::lock_guard lock(mutex);
    if (active) active->ticket->cancel();
}

void PlayerActions::update(Phase phase, uint64_t world, bool admitted, const Dispatch& dispatch) {
    assert(phase != Phase::Cleanup);
    std::shared_ptr<Work> work;
    {
        std::lock_guard lock(mutex);
        work = active;
    }
    if (!work || (phase == Phase::After && !work->started)) return;
    Result result{State::Cancelled, "player_action_cancelled"};
    if (work->request.world != world) {
        if (work->started) result.state = State::Uncertain;
        result.reason = "player_action_world_changed";
    } else if (work->ticket->cancelled.load(std::memory_order_acquire) || !admitted) {
        if (work->started) result = dispatch(work->request, Phase::Cleanup, work->frames);
    } else {
        result = dispatch(work->request, phase, work->frames);
    }
    std::lock_guard lock(mutex);
    assert(active == work);
    {
        std::lock_guard ticketLock(work->ticket->mutex);
        work->ticket->result = result;
    }
    if (terminal(result.state)) {
        active.reset();
        return;
    }
    work->started = true;
    if (phase == Phase::After) ++work->frames;
}

}
