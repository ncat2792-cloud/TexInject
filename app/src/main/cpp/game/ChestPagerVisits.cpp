#include "ChestPagerFeature.h"
#include "Startup.h"
#include "BlockData.h"
#include <algorithm>
#include <cassert>

namespace infinite::game {
namespace {
constexpr unsigned scanCells = 32;
constexpr std::chrono::seconds visitTimeout{8};
}

std::optional<chest::Location> ChestPagerFeature::location(Startup& startup, void* client, void* player,
    chest::Position position) const {
    PlayerEnvironment& environment = startup.playerEnvironment;
    void* dimension = reinterpret_cast<void*(*)(void*)>(environment.dimension)(player);
    const PlayerEnvironment::BlockSource source = environment.openBlocks(client, dimension);
    if (source.error) return {};
    const auto half = [&](chest::Position at) -> std::optional<chest::Pair> {
        const PlayerEnvironment::BlockView block = environment.readBlock(source, {at[0], at[1], at[2]});
        if (block.error) return {};
        const std::string id = blockIdentifier(field<const void*>(block.block, abi::PlayerEnvironment_blockLegacy));
        if (id != "minecraft:chest" && id != "minecraft:trapped_chest") return {};
        return startup.blockEntities.chestPair(source.source, at);
    };
    const std::optional<chest::Pair> first = half(position);
    if (!first) return {};
    std::optional<chest::Pair> second;
    if (first->partner) second = half(*first->partner);
    return chest::identify(position, *first, second);
}

void ChestPagerFeature::retire(Startup& startup) {
    assert(GameUpdate::active());
    startup.nativeUiItems.hidePager();
    if (session != 0) event("closed");
    if (opening) opening->cancel();
    opening.reset();
    if (owned) startup.containerScenes.retire(world == startup.worlds.revision());
    owned = false;
    phase = Visit::Idle;
    pages.clear();
    discovery.reset();
    discoveryComplete = preloading = cleanup = false;
    active = requested = -1;
    container.reset();
    contents.clear();
    backpack.clear();
    session = 0;
    scope.reset();
    snapshots.clear();
    ++revision;
}

bool ChestPagerFeature::finishVisit(Startup& startup) {
    if (world != startup.worlds.revision()) return true;
    const Transactions::Time now = Transactions::Clock::now();
    const std::optional<uint8_t> window = startup.inventoryPort.containerWindow(world);
    if (owned && phase == Visit::Opening && !startup.containerScenes.held()) {
        assert(opening);
        const PlayerActions::State state = opening->status().state;
        opening->cancel();
        if (state == PlayerActions::State::Submitted && now < deadline) return false;
    }
    if (owned && startup.containerScenes.held()) {
        if (window) closingWindow = *window;
        startup.containerScenes.retire(true);
        owned = false;
        phase = Visit::Closing;
        deadline = now + visitTimeout;
    }
    if (phase == Visit::Closing && window == closingWindow) {
        if (now < deadline) return false;
        error = "container_close_timeout";
    }
    return true;
}

void ChestPagerFeature::adopt(Startup& startup, void* player, void* client,
    const InventoryTransactionPort::Container& current) {
    const std::optional<chest::Location> found = location(startup, client, player, current.position);
    if (!found || (found->partner ? 54 : 27) != current.capacity ||
        !startup.containerScenes.visible(client, player, *found)) return;
    world = startup.worlds.revision();
    session = ++sessionSequence;
    error.clear();
    ++revision;
    pages.push_back({*found, {}, "unread"});
    active = requested = 0;
    event("opened");
    discovery.emplace(startup.playerEnvironment.playerPosition(player).point);
    nextDiscovery = Transactions::Clock::now() + std::chrono::seconds(4);
    container = current;
    phase = Visit::Ready;
    close(startup, player, client);
}

void ChestPagerFeature::discover(Startup& startup, void* player, void* client) {
    if (discoveryComplete) {
        if (Transactions::Clock::now() < nextDiscovery || pending || !moves.empty() || intent) return;
        discovery.emplace(startup.playerEnvironment.playerPosition(player).point);
        discoveryComplete = false;
        nextDiscovery = Transactions::Clock::now() + std::chrono::seconds(4);
    }
    assert(discovery);
    for (unsigned count = 0; count < scanCells && !discovery->done(); ++count) {
        const std::optional<chest::Position> position = discovery->next();
        if (!position) continue;
        const bool known = std::ranges::any_of(pages, [&](const Page& page) { return page.location.contains(*position); });
        if (known) continue;
        const std::optional<chest::Location> found = location(startup, client, player, *position);
        if (!found) continue;
        pages.push_back({*found, {}, "unread"});
        ++revision;
        retain();
        break;
    }
    discoveryComplete = discovery->done();
}

void ChestPagerFeature::close(Startup& startup, void* player, void* client) {
    assert(container && phase == Visit::Ready && !pending);
    closingWindow = container->window;
    if (owned) {
        startup.containerScenes.retire(true);
        owned = false;
    } else if (!startup.containerScenes.pop(client, player, pages[active].location)) {
        error = "container_scene_changed";
        stop(startup.inventoryTransactions);
        cleanup = true;
        return;
    }
    phase = Visit::Closing;
    deadline = Transactions::Clock::now() + visitTimeout;
    container.reset();
    contents.clear();
}

bool ChestPagerFeature::submitOpen(Startup& startup, void* player, const chest::Location& target) {
    const uint8_t selected = startup.inventoryReader.selectedHotbar(player);
    const std::optional<Transactions::Slot> held = startup.inventoryReader.transactionSlot(player,
        {Transactions::Position::playerInventory, selected});
    if (!held) return false;
    const chest::Position at = target.lead;
    PlayerActions::Request request{world, PlayerActions::Kind::Place};
    request.targeting = PlayerActions::Targeting::ExplicitBlock;
    request.block = PlayerActions::Block{at[0], at[1], at[2], 1};
    request.held = PlayerActions::Request::HeldStack{selected, held->stackId};
    const uint64_t expected = session;
    request.permit = [this, expected, &startup](void*, void*) {
        std::lock_guard lock(mutex);
        return enabled && session == expected && !cleanup && startup.authentication.authorized();
    };
    opening = startup.playerActions.submit(std::move(request));
    return true;
}

bool ChestPagerFeature::visit(Startup& startup, void* player, void* client, int target) {
    assert(target >= 0 && static_cast<size_t>(target) < pages.size());
    const Transactions::Time now = Transactions::Clock::now();
    const std::optional<uint8_t> window = startup.inventoryPort.containerWindow(world);
    if (phase == Visit::Closing) {
        if (window == closingWindow || (!window && !startup.playerObservation.controlAllowed(client))) {
            if (now >= deadline) { error = "container_close_timeout"; stop(startup.inventoryTransactions); cleanup = true; }
            return false;
        }
        phase = Visit::Idle;
    }
    if (phase == Visit::Ready) {
        if (startup.inventoryPort.container(world) != container) {
            error = "container_session_changed";
            stop(startup.inventoryTransactions);
            cleanup = true;
            return false;
        }
        if (target == active) return true;
        if (!pending) close(startup, player, client);
        return false;
    }
    if (phase == Visit::Opening) {
        const std::optional<InventoryTransactionPort::Container> current = startup.inventoryPort.container(world);
        if (current && pages[active].location.contains(current->position) && startup.containerScenes.held()) {
            const size_t capacity = pages[active].location.partner ? 54 : 27;
            if (current->capacity != capacity) { error = "container_capacity_changed"; stop(startup.inventoryTransactions); cleanup = true; return false; }
            container = current;
            phase = Visit::Ready;
            opening.reset();
            ++revision;
            return true;
        }
        const PlayerActions::Result state = opening->status();
        // PacketSender is only captured on 20 TPS frames where the game sends a packet; resubmit on quiet render frames.
        const bool waitingForSender = state.state == PlayerActions::State::Rejected && state.reason &&
            std::string_view(state.reason) == "player_action_sender_unavailable";
        if (waitingForSender && now < deadline && submitOpen(startup, player, pages[active].location)) return false;
        if (state.state == PlayerActions::State::Rejected || state.state == PlayerActions::State::Cancelled || now >= deadline) {
            pages[active].state = "failed";
            error = "container_open_failed";
            stop(startup.inventoryTransactions);
            cleanup = true;
        }
        return false;
    }
    if (window || !startup.playerObservation.controlAllowed(client)) {
        error = "manual_container_open";
        stop(startup.inventoryTransactions);
        cleanup = true;
        return false;
    }
    const std::optional<chest::Location> found = location(startup, client, player, pages[target].location.lead);
    if (found != pages[target].location) {
        pages[target].state = "failed";
        error = "chest_changed";
        stop(startup.inventoryTransactions);
        cleanup = true;
        return false;
    }
    const uint8_t selected = startup.inventoryReader.selectedHotbar(player);
    const std::optional<Transactions::Slot> held = startup.inventoryReader.transactionSlot(player,
        {Transactions::Position::playerInventory, selected});
    if (!held) { error = "held_stack_unavailable"; stop(startup.inventoryTransactions); return false; }
    if (!startup.containerScenes.arm(world, *found, player, startup.inventoryPort)) return false;
    owned = true;
    const bool changed = active != target;
    active = target;
    if (changed) event("pageChanged");
    pages[active].state = "loading";
    [[maybe_unused]] const bool submitted = submitOpen(startup, player, *found);
    assert(submitted);
    phase = Visit::Opening;
    deadline = now + visitTimeout;
    return false;
}

void ChestPagerFeature::plan() {
    const bool allRead = discoveryComplete && std::ranges::none_of(pages, [](const Page& value) {
        return value.state == "unread" || value.state == "loading";
    });
    if (preloading && allRead) preloading = false;
    if (!intent) return;
    const Intent requested = *intent;
    if (requested.all && !allRead) return;
    std::vector<chest::Page> source;
    for (size_t index = 0; index < pages.size(); ++index) {
        if ((!requested.all && requested.page != static_cast<int>(index)) || pages[index].state != "ready") continue;
        source.push_back({static_cast<int>(index), pages[index].slots});
    }
    if (source.empty()) { intent.reset(); outcome = "failed"; error = "chest_pages_unavailable"; return; }
    chest::Plan next;
    if (requested.name == "sort") next = chest::sort(source, backpack, requested.cross);
    else {
        next = chest::fetch(source, backpack, requested.item, requested.count);
    }
    intent.reset();
    if (!next.error.empty()) { outcome = "failed"; error = next.error; return; }
    const uint64_t ticket = order;
    begin(next);
    order = ticket;
}

}
