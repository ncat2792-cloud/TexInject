#pragma once

#include "Farming.h"
#include <chrono>
#include <functional>
#include <vector>

namespace infinite::breeding {

inline constexpr float nearbyRangeSquared = 9;

enum class Species {
    None, Cow, Sheep, Mooshroom, Goat, Pig, Chicken, Rabbit, Horse, Donkey,
    Llama, Wolf, Cat, Ocelot, Fox, Panda, Bee, Turtle, Axolotl, Hoglin,
    Strider, Frog, Camel, Sniffer, Armadillo, Player, Villager
};
using Position = std::array<float, 3>;
using Time = std::chrono::steady_clock::time_point;
struct Animal {
    uint64_t key;
    Species species;
    Position position;
    bool ready, inLove, cooldownKnown;
};
struct Eligibility {
    bool baby, inLove, tamed;
    int32_t health, maximumHealth;
    std::optional<int32_t> cooldown;
};
Species species(std::string_view identifier);
std::string_view identifier(Species species);
bool requiresTame(Species species);
bool prankTarget(Species species);
bool feedable(Species species, const Eligibility& state);
bool food(Species species, std::string_view identifier);
std::optional<uint16_t> foodSlot(const farming::Inventory& inventory, Species species);
std::optional<uint16_t> rodSlot(const farming::Inventory& inventory);
float distanceSquared(const Position& first, const Position& second);
bool clearLine(const Position& from, const Position& to, const std::function<bool(int32_t, int32_t, int32_t)>& clear);
bool transparent(std::string_view identifier);

class Attempts {
public:
    bool blocked(uint64_t key, Time now) const;
    bool reserve(const Animal& animal, Time now);
    void observe(const Animal& animal, Time now);
    void notSent(uint64_t key, Time now);
    void reset();

private:
    static constexpr size_t historyLimit = 64;
    struct Entry {
        uint64_t key;
        Time until;
        bool clientTimer, sawLove;
    };
    std::array<std::optional<Entry>, historyLimit> entries{};
};

}
