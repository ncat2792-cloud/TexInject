#include "AutoFarmerFeature.h"
#include "Startup.h"
#include "BlockData.h"
#include <algorithm>
#include <cassert>
#include <cmath>

namespace infinite::game {
namespace {
constexpr float maximumReach = 5.0f, visibilityStep = 0.4f;
constexpr unsigned scanReads = 24, verificationReads = 14;
constexpr std::chrono::milliseconds manualPause{1500};
}

AutoFarmerFeature::Surface AutoFarmerFeature::surface(Startup& startup, void* player, void* client,
    Position target, farming::Crop expected) const {
    PlayerEnvironment& environment = startup.playerEnvironment;
    void* dimension = reinterpret_cast<void*(*)(void*)>(environment.dimension)(player);
    const PlayerEnvironment::BlockSource source = environment.openBlocks(client, dimension);
    if (source.error) return Surface::Unavailable;
    const PlayerEnvironment::BlockView crop = environment.readBlock(source, {target.x, target.y, target.z});
    const PlayerEnvironment::BlockView soil = environment.readBlock(source, {target.x, target.y - 1, target.z});
    if (crop.error || soil.error) return Surface::Unavailable;
    if (blockIdentifier(field<const void*>(soil.block, abi::PlayerEnvironment_blockLegacy)) != "minecraft:farmland")
        return Surface::Other;
    const std::string name = blockIdentifier(field<const void*>(crop.block, abi::PlayerEnvironment_blockLegacy));
    if (name == "minecraft:air") return Surface::Empty;
    if (farming::crop(name) != expected) return Surface::Other;
    const uint16_t growth = field<uint16_t>(crop.block, abi::PlayerEnvironment_blockData);
    if (farming::mature(expected, growth)) return Surface::Mature;
    return Surface::Planted;
}

std::optional<std::pair<farming::Position, farming::Crop>> AutoFarmerFeature::find(
    Startup& startup, void* player, void* client) {
    PlayerEnvironment& environment = startup.playerEnvironment;
    void* dimension = reinterpret_cast<void*(*)(void*)>(environment.dimension)(player);
    const PlayerEnvironment::BlockSource source = environment.openBlocks(client, dimension);
    if (source.error) return {};
    const std::array<float, 3> origin = environment.playerPosition(player).point;
    const Position anchor{static_cast<int32_t>(std::floor(origin[0])), static_cast<int32_t>(std::floor(origin[1])),
        static_cast<int32_t>(std::floor(origin[2]))};
    unsigned reads = 0;
    const Time now = Transactions::Clock::now();
    const auto visible = [&](Position target, const std::array<float, 3>& delta) {
        const float distance = std::hypot(delta[0], delta[1], delta[2]);
        const int steps = std::max(1, static_cast<int>(std::ceil(distance / visibilityStep)));
        Position previous = anchor;
        for (int step = 1; step < steps; ++step) {
            const float ratio = static_cast<float>(step) / steps;
            const Position cell{static_cast<int32_t>(std::floor(origin[0] + delta[0] * ratio)),
                static_cast<int32_t>(std::floor(origin[1] + delta[1] * ratio)),
                static_cast<int32_t>(std::floor(origin[2] + delta[2] * ratio))};
            if (cell == previous || cell == target) continue;
            previous = cell;
            ++reads;
            const PlayerEnvironment::BlockView obstruction = environment.readBlock(source, {cell.x, cell.y, cell.z});
            if (obstruction.error) return false;
            const std::string name = blockIdentifier(field<const void*>(obstruction.block, abi::PlayerEnvironment_blockLegacy));
            if (name != "minecraft:air" && farming::crop(name) == farming::Crop::None) return false;
        }
        return true;
    };
    unsigned watchReads = 0;
    while (reads < scanReads) {
        Position target;
        if (scanPending) {
            target = *scanPending;
            scanPending.reset();
        } else {
            std::optional<Position> watched;
            if (watchReads < 4) {
                watched = scan.watched(anchor);
                ++watchReads;
            }
            if (watched) target = *watched;
            else target = scan.next(anchor);
        }
        const std::array<float, 3> delta{target.x + 0.5f - origin[0], target.y + 0.5f - origin[1],
            target.z + 0.5f - origin[2]};
        ++reads;
        if (std::hypot(delta[0], delta[1], delta[2]) > maximumReach) continue;
        const bool deferredTarget = std::ranges::any_of(deferred, [&](const std::optional<Deferred>& item) {
            return item && item->target == target && now < item->until;
        });
        if (deferredTarget) continue;
        const PlayerEnvironment::BlockView block = environment.readBlock(source, {target.x, target.y, target.z});
        if (block.error) continue;
        const std::string name = blockIdentifier(field<const void*>(block.block, abi::PlayerEnvironment_blockLegacy));
        const farming::Crop crop = farming::crop(name);
        if (crop == farming::Crop::None) {
            scan.forget(target);
            continue;
        }
        if (!farming::mature(crop, field<uint16_t>(block.block, abi::PlayerEnvironment_blockData))) {
            scan.remember(target);
            continue;
        }
        scan.forget(target);
        if (reads + verificationReads > scanReads) {
            scanPending = target;
            return {};
        }
        ++reads;
        const PlayerEnvironment::BlockView soil = environment.readBlock(source, {target.x, target.y - 1, target.z});
        if (soil.error || blockIdentifier(field<const void*>(soil.block, abi::PlayerEnvironment_blockLegacy)) != "minecraft:farmland")
            continue;
        if (visible(target, delta)) return std::pair{target, crop};
    }
    assert(reads <= scanReads);
    return {};
}

bool AutoFarmerFeature::permit(Startup& startup, void* player, void* client, uint64_t run, bool planting) {
    std::lock_guard lock(mutex);
    if (!enabled || !active || active->id != run || active->scope.world != startup.worlds.revision() ||
        !startup.authentication.authorized() ||
        active->actor != actor(startup, player) || active->userSequence != startup.hotbarSelection.userSequence() ||
        startup.inventoryPort.manualWindowOpen(active->scope.world)) return false;
    if (!planting) {
        const farming::Inventory inventory = startup.inventoryReader.automationInventory(player, InventoryReader::AutomationFields::Farming);
        if (inventory.selected != active->selected ||
            !farming::sameItem(inventory.slots[inventory.selected], active->expected, true) ||
            !farming::harvestable(inventory.slots[inventory.selected])) return false;
    }
    const Surface observed = surface(startup, player, client, active->target, active->crop);
    if (planting) return active->phase == Phase::Plant && observed == Surface::Empty;
    return active->phase == Phase::Harvest && observed == Surface::Mature;
}

bool AutoFarmerFeature::intercept(Startup& startup, void* game, void* mode,
    const MiningObservation::Position& position, uint8_t face) {
    std::lock_guard lock(mutex);
    if (!enabled || !ready(startup) || !startup.visibleWorld || !startup.authentication.authorized()) return false;
    const uint64_t revision = startup.worlds.revision();
    if (startup.inventoryPort.manualWindowOpen(revision)) return false;
    void* client = startup.clients.primary(game);
    if (!client || !startup.playerObservation.controlAllowed(client)) return false;
    void* player = startup.clients.player(client);
    if (!player || actor(startup, player).mode != reinterpret_cast<uintptr_t>(mode)) return false;
    PlayerEnvironment& environment = startup.playerEnvironment;
    void* dimension = reinterpret_cast<void*(*)(void*)>(environment.dimension)(player);
    const PlayerEnvironment::BlockSource source = environment.openBlocks(client, dimension);
    if (source.error) return false;
    const PlayerEnvironment::BlockView block = environment.readBlock(source, {position.x, position.y, position.z});
    if (block.error) return false;
    const farming::Crop crop = farming::crop(blockIdentifier(field<const void*>(block.block, abi::PlayerEnvironment_blockLegacy)));
    const Position target{position.x, position.y, position.z};
    if (!farming::mature(crop, field<uint16_t>(block.block, abi::PlayerEnvironment_blockData)) ||
        surface(startup, player, client, target, crop) != Surface::Mature) {
        if (active) finish(startup);
        pausedUntil = Transactions::Clock::now() + manualPause;
        return false;
    }
    if (active) return true;
    if (pending || action) return false;
    const std::optional<uint64_t> connection = startup.worlds.connectionGeneration(revision);
    if (!connection) return false;
    try { return begin(startup, player, {revision, *connection}, target, crop, face); }
    catch (const Error& failure) {
        if (failure.code != "inventory_unavailable" && failure.code != "inventory_wire") throw;
        error = failure.code;
        return false;
    }
}

}
