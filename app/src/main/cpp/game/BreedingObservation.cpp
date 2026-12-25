#include "PlayerEnvironment.h"
#include "ActorComponents.h"
#include "BlockData.h"
#include <algorithm>
#include <cassert>

namespace infinite::game {

void PlayerEnvironment::installBreeding(Signatures& signatures) {
    if (breedingReady()) return;
    install(Kind::Spatial, signatures);
    install(Kind::Health, signatures);
    install(Kind::Blocks, signatures);
    signatures.resolve("Actor_getDefinitionIdentifierComponent");
    signatures.resolve("ActorDefinitionIdentifierComponent_getCanonicalName");
    signatures.resolve("Actor_motionFromContextWitness");
    signatures.resolve("ActorOwner_motionGetWitness");
    signatures.resolve("Actor_breedableLayoutWitness");
    signatures.resolve("BreedableComponent_getCooldown");
    signatures.resolve("BreedableComponent_decrementCooldown");
    const uintptr_t isBaby = signatures.resolve("Actor_isBaby");
    const uintptr_t flags = signatures.resolve("Actor_getStatusFlag");
    const uintptr_t dataFlags = signatures.resolve("ActorData_getFlag");
    const uintptr_t love = signatures.resolve("Molang_isInLoveEvaluator");
    const uintptr_t tame = signatures.resolve("AutoBreed_tamedWitness");
    const Image& image = signatures.image();
    if (image.branch(isBaby + abi::Breeding_babyFlagsOffset, false) != dataFlags ||
        image.branch(flags + abi::Breeding_actorFlagsOffset, false) != dataFlags ||
        image.branch(love + abi::Breeding_loveFlagsOffset) != flags ||
        image.branch(tame + abi::Breeding_tameFlagsOffset) != flags)
        throw Error("game_signature", "交配状态的幼年、示爱或驯服标志关系已变化");
    baby = isBaby;
    breedingFlags = flags;
    breedingInstalled.store(true, std::memory_order_release);
}

std::optional<breeding::Animal> PlayerEnvironment::breedingAnimal(void* actor) const {
    assert(breedingReady());
    const breeding::Species species = breeding::species(actorIdentifier(actor));
    if (species == breeding::Species::None) return {};
    const std::optional<Location> location = actorLocation(actor);
    if (!location) return {};
    const int32_t currentHealth = reinterpret_cast<int32_t(*)(const void*)>(health)(actor);
    breeding::Animal animal{actorMap::remoteKey(actor), species,
        {location->point.x, location->point.y, location->point.z}, false, false, false};
    if (breeding::prankTarget(species)) {
        if (currentHealth <= 0) return {};
        return animal;
    }
    const std::optional<ActorComponent> component = actorComponent(actor, abi::Breeding_componentHash);
    std::optional<int32_t> timer;
    if (component) {
        const void* data = actorComponentData(*component, abi::Breeding_componentBytes);
        timer = field<int32_t>(data, abi::Breeding_cooldownOffset);
        animal.cooldownKnown = true;
    }
    const bool young = reinterpret_cast<bool(*)(const void*)>(baby)(actor);
    using Flag = bool(*)(const void*, int32_t);
    const Flag flag = reinterpret_cast<Flag>(breedingFlags);
    animal.inLove = flag(actor, abi::Breeding_loveFlag);
    const bool tamed = flag(actor, abi::Breeding_tameFlag);
    const int32_t maximum = reinterpret_cast<int32_t(*)(const void*)>(maxHealth)(actor);
    animal.ready = breeding::feedable(species, {young, animal.inLove, tamed, currentHealth, maximum, timer});
    return animal;
}

std::vector<breeding::Animal> PlayerEnvironment::breedingAnimals(void* player) const {
    const Position origin = playerPosition(player);
    void* currentDimension = reinterpret_cast<void*(*)(void*)>(dimension)(player);
    std::vector<breeding::Animal> animals;
    if (!currentDimension) return animals;
    constexpr size_t animalLimit = 32;
    constexpr float observationRangeSquared = 16;
    animals.reserve(animalLimit);
    const auto nearer = [&](const breeding::Animal& first, const breeding::Animal& second) {
        return breeding::distanceSquared(first.position, origin.point) < breeding::distanceSquared(second.position, origin.point);
    };
    visitRemoteActors(player, currentDimension, [&](void* actor) {
        const Vec3 point = *reinterpret_cast<const Vec3*(*)(const void*)>(position)(actor);
        const breeding::Position location{point.x, point.y, point.z};
        if (breeding::distanceSquared(location, origin.point) > observationRangeSquared) return true;
        const std::optional<breeding::Animal> animal = breedingAnimal(actor);
        if (!animal) return true;
        if (animals.size() < animalLimit) animals.push_back(*animal);
        else if (nearer(*animal, animals.back())) animals.back() = *animal;
        std::ranges::sort(animals, nearer);
        return true;
    });
    return animals;
}

bool PlayerEnvironment::breedingVisible(void* player, void* client, breeding::Position target) const {
    const Position origin = playerPosition(player);
    target[1] += 0.5f;
    void* currentDimension = reinterpret_cast<void*(*)(void*)>(dimension)(player);
    const BlockSource source = openBlocks(client, currentDimension);
    if (source.error) return false;
    return breeding::clearLine(origin.point, target, [&](int32_t x, int32_t y, int32_t z) {
        const BlockView block = readBlock(source, {x, y, z});
        if (block.error) return false;
        return breeding::transparent(blockIdentifier(field<const void*>(block.block, abi::PlayerEnvironment_blockLegacy)));
    });
}

}
