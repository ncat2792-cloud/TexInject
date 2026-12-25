#pragma once

#include "core/Json.h"
#include "DisplayNames.h"
#include <map>
#include <set>
#include <vector>

namespace infinite {

class Crafting {
public:
    struct Item {
        std::string id;
        int aux;
        std::string key() const;
        bool operator==(const Item&) const = default;
        bool operator<(const Item& other) const { return key() < other.key(); }
    };
    using Ledger = std::map<Item, int64_t>;
    using Selections = std::map<std::string, std::string>;

    explicit Crafting(const cJSON& document);
    static bool supports(std::string_view operation);
    static bool validArguments(std::string_view operation, const cJSON* arguments);
    Json query(std::string_view operation, const cJSON* arguments, const DisplayNames& names) const;
    Json targets(const std::string& query, const DisplayNames& names) const;
    Json checklist(const cJSON& request, const cJSON& snapshot, const DisplayNames& names) const;
    Item canonical(std::string id, int aux) const;
    Json plan(const Item& target, int64_t quantity, Ledger inventory,
        const Selections& selections = {}) const;

private:
    struct Ingredient { int64_t count; std::vector<Item> choices; };
    struct Recipe {
        std::string id, type, station;
        Item output;
        int64_t outputCount;
        std::vector<Ingredient> ingredients;
    };
    class Calculation;
    std::vector<const Recipe*> recipesFor(const Item& item) const;
    Json summary(const Recipe& recipe) const;
    Json detail(const Recipe& recipe) const;
    Json info() const;
    Json fromSnapshot(const Item& target, int quantity, const std::string& snapshot) const;
    void describeOptions(cJSON& decision, const DisplayNames& names) const;
    std::vector<Recipe> recipes;
    std::map<std::string, size_t> byId;
    std::map<std::string, std::vector<size_t>> byStation, byOutput;
    std::map<Item, Item> aliases;
    std::map<std::string, std::string> renamed;
    std::set<Item> items;
    std::set<std::string> knownIngredients;
    std::string sourceVersion;
    int sourceCount;
};

}
