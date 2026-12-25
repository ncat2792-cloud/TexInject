#include "AutoBreedFeature.h"
#include "Startup.h"
#include <cassert>

namespace infinite::game {

std::optional<breeding::Animal> AutoBreedFeature::refresh(Startup& startup, void* player, uint64_t key) const {
    PlayerEnvironment& environment = startup.playerEnvironment;
    void* dimension = reinterpret_cast<void*(*)(void*)>(environment.dimension)(player);
    if (!dimension) return {};
    void* actor = environment.remoteActor(player, dimension, key);
    if (!actor) return {};
    return environment.breedingAnimal(actor);
}

bool AutoBreedFeature::permit(Startup& startup, void* player, void* client, uint64_t run, uint64_t target) {
    std::lock_guard lock(mutex);
    if (!enabled || !active || active->id != run || active->scope.world != startup.worlds.revision() ||
        !startup.authentication.authorized() || active->actor != actor(startup, player) ||
        active->userSequence != startup.hotbarSelection.userSequence() || startup.inventoryPort.manualWindowOpen(active->scope.world))
        return false;
    const farming::Inventory inventory = startup.inventoryReader.automationInventory(player, InventoryReader::AutomationFields::Identity);
    if (inventory.selected != active->selected || !farming::sameItem(inventory.slots[inventory.selected], active->food, true)) return false;
    const breeding::Position origin = startup.playerEnvironment.playerPosition(player).point;
    if (active->prank && feedingAvailable(inventory, origin)) return false;
    if (target == 0) return active->prank && active->phase == Phase::Prank;
    const std::optional<breeding::Animal> animal = refresh(startup, player, target);
    if (!animal || breeding::distanceSquared(animal->position, origin) > breeding::nearbyRangeSquared) return false;
    if (!startup.playerEnvironment.breedingVisible(player, client, animal->position)) return false;
    if (active->prank) return active->phase == Phase::Prank && breeding::prankTarget(animal->species);
    assert(active->animal);
    return active->phase == Phase::Feed && animal->key == active->animal->key && animal->species == active->animal->species &&
        animal->ready && breeding::food(animal->species, active->food.identifier);
}

}
