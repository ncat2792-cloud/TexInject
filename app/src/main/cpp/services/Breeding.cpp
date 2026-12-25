#include "Breeding.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <limits>

namespace infinite::breeding {
namespace {
constexpr uint16_t hotbarSlots = InventoryTransactions::Position::hotbarSlots;
constexpr float maximumRayDistanceSquared = 20.25f;
constexpr std::array<std::string_view, 27> identifiers{
    "", "minecraft:cow", "minecraft:sheep", "minecraft:mooshroom", "minecraft:goat", "minecraft:pig",
    "minecraft:chicken", "minecraft:rabbit", "minecraft:horse", "minecraft:donkey", "minecraft:llama",
    "minecraft:wolf", "minecraft:cat", "minecraft:ocelot", "minecraft:fox", "minecraft:panda", "minecraft:bee",
    "minecraft:turtle", "minecraft:axolotl", "minecraft:hoglin", "minecraft:strider", "minecraft:frog",
    "minecraft:camel", "minecraft:sniffer", "minecraft:armadillo", "minecraft:player", "minecraft:villager"};

int cost(std::string_view name) {
    if (name == "minecraft:enchanted_golden_apple" || name == "minecraft:appleEnchanted") return 2;
    if (name == "minecraft:golden_apple") return 1;
    return 0;
}
}

Species species(std::string_view name) {
    if (name == "minecraft:villager_v2") return Species::Villager;
    for (size_t index = 1; index < identifiers.size(); ++index)
        if (name == identifiers[index]) return static_cast<Species>(index);
    return Species::None;
}

std::string_view identifier(Species value) {
    const size_t index = static_cast<size_t>(value);
    assert(index > 0 && index < identifiers.size());
    return identifiers[index];
}

bool requiresTame(Species value) {
    return value == Species::Horse || value == Species::Donkey || value == Species::Llama ||
        value == Species::Wolf || value == Species::Cat;
}

bool prankTarget(Species value) { return value == Species::Player || value == Species::Villager; }

bool feedable(Species species, const Eligibility& state) {
    const bool tameRequired = requiresTame(species);
    const bool healthy = state.health > 0 && state.maximumHealth >= state.health &&
        (!tameRequired || state.health == state.maximumHealth);
    const bool cooled = !state.cooldown || (*state.cooldown >= -1 && *state.cooldown <= 0);
    return !state.baby && !state.inLove && (!tameRequired || state.tamed) && healthy && cooled;
}

bool food(Species value, std::string_view name) {
    if (!name.starts_with("minecraft:")) return false;
    name.remove_prefix(std::string_view("minecraft:").size());
    switch (value) {
    case Species::Cow:
    case Species::Sheep:
    case Species::Mooshroom:
    case Species::Goat: return name == "wheat";
    case Species::Pig: return name == "carrot" || name == "potato" || name == "beetroot";
    case Species::Chicken:
        return name == "wheat_seeds" || name == "beetroot_seeds" || name == "melon_seeds" ||
            name == "pumpkin_seeds" || name == "torchflower_seeds" || name == "pitcher_pod";
    case Species::Rabbit: return name == "carrot" || name == "dandelion" || name == "golden_carrot";
    case Species::Horse:
    case Species::Donkey:
        return name == "golden_carrot" || name == "golden_apple" || name == "enchanted_golden_apple" || name == "appleEnchanted";
    case Species::Llama: return name == "hay_block";
    case Species::Wolf:
        return name == "beef" || name == "cooked_beef" || name == "chicken" || name == "cooked_chicken" ||
            name == "porkchop" || name == "cooked_porkchop" || name == "mutton" || name == "cooked_mutton" ||
            name == "muttonRaw" || name == "muttonCooked" || name == "rabbit" || name == "cooked_rabbit" || name == "rotten_flesh";
    case Species::Cat:
    case Species::Ocelot: return name == "cod" || name == "fish" || name == "salmon";
    case Species::Fox: return name == "sweet_berries" || name == "glow_berries";
    case Species::Panda: return name == "bamboo";
    case Species::Bee: {
        constexpr std::array<std::string_view, 26> flowers{
            "poppy", "blue_orchid", "allium", "azure_bluet", "red_tulip", "orange_tulip", "white_tulip", "pink_tulip",
            "oxeye_daisy", "cornflower", "lily_of_the_valley", "dandelion", "wither_rose", "sunflower", "lilac",
            "rose_bush", "peony", "flowering_azalea", "azalea_leaves_flowered", "mangrove_propagule", "pitcher_plant",
            "torchflower", "cherry_leaves", "pink_petals", "wildflowers", "cactus_flower"};
        return std::ranges::find(flowers, name) != flowers.end();
    }
    case Species::Turtle: return name == "seagrass";
    case Species::Axolotl: return name == "tropical_fish_bucket";
    case Species::Hoglin: return name == "crimson_fungus";
    case Species::Strider: return name == "warped_fungus";
    case Species::Frog: return name == "slime_ball";
    case Species::Camel: return name == "cactus";
    case Species::Sniffer: return name == "torchflower_seeds";
    case Species::Armadillo: return name == "spider_eye";
    case Species::None:
    case Species::Player:
    case Species::Villager: return false;
    }
    std::abort();
}

std::optional<uint16_t> foodSlot(const farming::Inventory& inventory, Species value) {
    const auto matches = [&](uint16_t index) {
        const farming::Item& item = inventory.slots[index];
        return item.count > 0 && item.networkId > 0 && food(value, item.identifier);
    };
    if (matches(inventory.selected)) return inventory.selected;
    std::optional<uint16_t> best;
    for (uint16_t index = 0; index < inventory.slots.size(); ++index) {
        if (!matches(index)) continue;
        if (!best || cost(inventory.slots[index].identifier) < cost(inventory.slots[*best].identifier) ||
            (cost(inventory.slots[index].identifier) == cost(inventory.slots[*best].identifier) && index < hotbarSlots && *best >= hotbarSlots))
            best = index;
    }
    return best;
}

std::optional<uint16_t> rodSlot(const farming::Inventory& inventory) {
    const auto matches = [&](uint16_t index) {
        const farming::Item& item = inventory.slots[index];
        return item.count > 0 && item.networkId > 0 && item.identifier == "minecraft:end_rod";
    };
    if (matches(inventory.selected)) return inventory.selected;
    for (uint16_t index = 0; index < inventory.slots.size(); ++index) if (matches(index)) return index;
    return {};
}

float distanceSquared(const Position& first, const Position& second) {
    const float x = first[0] - second[0], y = first[1] - second[1], z = first[2] - second[2];
    return x * x + y * y + z * z;
}

bool transparent(std::string_view name) {
    return name == "minecraft:air" || name == "minecraft:water" || name == "minecraft:flowing_water" ||
        name == "minecraft:lava" || name == "minecraft:flowing_lava" || name == "minecraft:short_grass" ||
        name == "minecraft:tallgrass" || name == "minecraft:tall_grass" || name == "minecraft:seagrass" ||
        name == "minecraft:tall_seagrass" || name == "minecraft:fern" || name == "minecraft:large_fern";
}

bool clearLine(const Position& from, const Position& to,
    const std::function<bool(int32_t, int32_t, int32_t)>& clear) {
    if (distanceSquared(from, to) > maximumRayDistanceSquared) return false;
    std::array<int32_t, 3> cell{}, end{}, step{};
    std::array<double, 3> next{}, delta{};
    constexpr double infinity = std::numeric_limits<double>::infinity();
    for (size_t axis = 0; axis < cell.size(); ++axis) {
        cell[axis] = static_cast<int32_t>(std::floor(from[axis]));
        end[axis] = static_cast<int32_t>(std::floor(to[axis]));
        const double difference = static_cast<double>(to[axis]) - from[axis];
        if (difference == 0) {
            next[axis] = infinity;
            delta[axis] = infinity;
            continue;
        }
        step[axis] = -1;
        int32_t border = cell[axis];
        if (difference > 0) {
            step[axis] = 1;
            ++border;
        }
        delta[axis] = std::abs(1 / difference);
        next[axis] = (border - static_cast<double>(from[axis])) / difference;
    }
    constexpr unsigned cellLimit = 16;
    constexpr double tiedAxisTolerance = 1e-12;
    for (unsigned visits = 0; visits < cellLimit; ++visits) {
        if (!clear(cell[0], cell[1], cell[2])) return false;
        if (cell == end) return true;
        const double distance = std::min({next[0], next[1], next[2]});
        if (!std::isfinite(distance) || distance > 1) return false;
        for (size_t axis = 0; axis < cell.size(); ++axis) {
            if (next[axis] > distance + tiedAxisTolerance) continue;
            cell[axis] += step[axis];
            next[axis] += delta[axis];
        }
    }
    return false;
}

bool Attempts::blocked(uint64_t key, Time now) const {
    for (const std::optional<Entry>& item : entries)
        if (item && item->key == key && now < item->until) return true;
    return false;
}

bool Attempts::reserve(const Animal& animal, Time now) {
    const Entry attempt{animal.key, now + std::chrono::seconds(65), !animal.cooldownKnown, false};
    for (std::optional<Entry>& item : entries) {
        if (item && item->key == animal.key) {
            item = attempt;
            return true;
        }
    }
    for (std::optional<Entry>& item : entries) {
        if (item && now < item->until) continue;
        item = attempt;
        return true;
    }
    return false;
}

void Attempts::observe(const Animal& animal, Time now) {
    for (std::optional<Entry>& item : entries) {
        if (!item || item->key != animal.key || !item->clientTimer) continue;
        if (animal.inLove || item->sawLove) item->until = std::max(item->until, now + std::chrono::minutes(5));
        item->sawLove = animal.inLove;
        return;
    }
}

void Attempts::notSent(uint64_t key, Time now) {
    for (std::optional<Entry>& item : entries) {
        if (!item || item->key != key) continue;
        item->until = now + std::chrono::milliseconds(1500);
        return;
    }
    assert(false);
}

void Attempts::reset() { entries = {}; }

}
