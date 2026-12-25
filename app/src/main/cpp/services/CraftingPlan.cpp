#include "CraftingJson.h"
#include <algorithm>
#include <tuple>

namespace infinite {
namespace {
using Item = Crafting::Item;
using crafting::append;
using crafting::array;
using crafting::itemJson;
using crafting::matches;
using crafting::rejected;
using crafting::set;
using crafting::setBool;
using crafting::setNumber;

constexpr int64_t maxQuantity = 1'000'000'000;

int64_t add(int64_t first, int64_t second) {
    if (first > maxQuantity - second) throw Error("quantity_overflow", "配方数量超过计算范围");
    return first + second;
}
int64_t multiply(int64_t first, int64_t second) {
    if (first > maxQuantity / second) throw Error("quantity_overflow", "配方数量超过计算范围");
    return first * second;
}
int64_t ceilDiv(int64_t value, int64_t divisor) { return value / divisor + (value % divisor != 0); }

struct Score {
    bool blocked = false, cycle = false;
    int64_t missing = 0, work = 0;
    auto rank() const { return std::tie(blocked, cycle, missing, work); }
    Score operator+(const Score& other) const {
        return {blocked || other.blocked, cycle || other.cycle,
            std::min(INT64_MAX - other.missing, missing) + other.missing,
            std::min(INT64_MAX - other.work, work) + other.work};
    }
};

}

class Crafting::Calculation {
public:
    Calculation(const Crafting& book, const Selections& selections, Ledger stock)
        : book(book), selections(selections), stock(std::move(stock)) {}

    Json calculate(const Item& target, int64_t quantity) {
        expand(target, quantity, {}, 0);
        Json materialRows = array();
        for (auto& [item, row] : materials) append(*materialRows, std::move(row));
        Json result = object();
        setBool(*result, "ready", true);
        set(*result, "target", itemJson(target));
        setNumber(*result, "requested", quantity);
        setNumber(*result, "targetFromInventory", targetFromInventory);
        set(*result, "materials", std::move(materialRows));
        set(*result, "steps", std::move(steps));
        set(*result, "leftovers", quantities(surplus));
        set(*result, "inventoryUsed", quantities(inventoryUsed));
        set(*result, "decisions", std::move(decisions));
        set(*result, "warnings", std::move(warnings));
        return result;
    }

private:
    const Crafting& book;
    const Selections& selections;
    Ledger stock, surplus, inventoryUsed;
    std::map<Item, Json> materials;
    Json steps = array(), decisions = array(), warnings = array();
    std::map<std::string, Score> scores;
    std::set<std::string> warningKeys;
    int nodes = 0, estimates = 0;
    int64_t targetFromInventory = 0;

    static Json quantities(const Ledger& ledger) {
        Json result = array();
        for (const auto& [item, count] : ledger) {
            if (count <= 0) continue;
            Json row = itemJson(item);
            setNumber(*row, "count", count);
            append(*result, std::move(row));
        }
        return result;
    }
    void warn(const std::string& code, const Item* item = nullptr, const std::string& detail = "") {
        if (!warningKeys.insert(code + "|" + (item ? item->key() : "") + "|" + detail).second) return;
        Json row = object();
        set(*row, "code", code);
        set(*row, "detail", detail);
        if (item) set(*row, "item", itemJson(*item));
        append(*warnings, std::move(row));
    }
    int64_t consume(Ledger& ledger, const Item& wanted, int64_t requested, bool fromInventory = false) {
        auto remaining = requested;
        for (auto& [item, count] : ledger) if (matches(wanted, item)) {
            const auto taken = std::min(count, remaining);
            count -= taken;
            remaining -= taken;
            if (fromInventory && taken) inventoryUsed[item] = add(inventoryUsed[item], taken);
        }
        return requested - remaining;
    }
    int64_t available(const Item& wanted) const {
        int64_t total = 0;
        for (const auto* ledger : {&stock, &surplus}) for (const auto& [item, count] : *ledger)
            if (matches(wanted, item)) total = std::min(maxQuantity, total + count);
        return total;
    }
    std::string selected(const std::string& key, const std::vector<std::string>& options) {
        const auto request = selections.find(key);
        std::string value;
        if (request != selections.end()) value = request->second;
        else {
            for (const cJSON* decision = decisions->child; decision; decision = decision->next) {
                if (stringField(decision, "key") == key) value = stringField(decision, "selectedValue");
            }
        }
        if (value.empty()) return value;
        if (std::find(options.begin(), options.end(), value) != options.end()) return value;
        warn("stale_selection", nullptr, key);
        return "";
    }
    void decide(const std::string& key, const char* kind, const Item& subject, const std::string& value, Json options) {
        if (cJSON_GetArraySize(options.get()) < 2) return;
        Json row = object();
        set(*row, "key", key);
        set(*row, "kind", kind);
        set(*row, "subjectItem", itemJson(subject));
        set(*row, "selectedValue", value);
        set(*row, "options", std::move(options));
        for (cJSON* old = decisions->child; old; old = old->next) {
            if (stringField(old, "key") != key) continue;
            if (!cJSON_ReplaceItemViaPointer(decisions.get(), old, row.get())) std::abort();
            row.release();
            return;
        }
        append(*decisions, std::move(row));
    }
    Score recipeScore(const Recipe& recipe, int64_t quantity, std::set<std::string> path, int depth) {
        auto memoKey = recipe.id + "|" + std::to_string(quantity) + "|";
        for (const auto& ancestor : path) memoKey += ancestor + ",";
        memoKey += "|" + std::to_string(depth);
        const auto cached = scores.find(memoKey);
        if (cached != scores.end()) return cached->second;
        path.insert(recipe.output.key());
        const auto batches = ceilDiv(quantity, recipe.outputCount);
        Score score{false, false, 0, 1};
        for (size_t index = 0; index < recipe.ingredients.size(); ++index) {
            const auto& ingredient = recipe.ingredients[index];
            if (ingredient.count > maxQuantity / batches) return {true, false, maxQuantity, 0};
            const auto choice = selections.find("ingredient:" + recipe.id + ":" + std::to_string(index));
            const bool explicitChoice = choice != selections.end() && std::any_of(ingredient.choices.begin(),
                ingredient.choices.end(), [&](const Item& item) { return item.key() == choice->second; });
            Score best{true, true, INT64_MAX, INT64_MAX};
            for (const auto& item : ingredient.choices) {
                if (explicitChoice && item.key() != choice->second) continue;
                const auto candidate = estimate(item, ingredient.count * batches, path, depth + 1);
                if (candidate.rank() < best.rank()) best = candidate;
            }
            score = score + best;
        }
        scores.emplace(std::move(memoKey), score);
        return score;
    }
    Score estimate(const Item& item, int64_t quantity, std::set<std::string> path, int depth) {
        if (++estimates > 16384) throw Error("search_limit", "配方搜索超过预算");
        const auto remaining = quantity - std::min(quantity, available(item));
        if (!remaining) return {};
        if (path.contains(item.key())) return {false, true, remaining, 0};
        if (depth > 32) return {true, false, remaining, 0};
        auto recipes = book.recipesFor(item);
        if (recipes.empty()) return {false, false, remaining, 0};
        const auto selection = selections.find("recipe:" + item.key());
        if (selection != selections.end()) {
            const auto found = std::find_if(recipes.begin(), recipes.end(), [&](const auto* recipe) { return recipe->id == selection->second; });
            if (found != recipes.end()) recipes = {*found};
        }
        path.insert(item.key());
        Score best{true, true, INT64_MAX, INT64_MAX};
        for (const auto* recipe : recipes) {
            const auto candidate = recipeScore(*recipe, remaining, path, depth);
            if (candidate.rank() < best.rank()) best = candidate;
        }
        return best;
    }
    void expand(const Item& item, int64_t quantity, std::set<std::string> path, int depth) {
        if (depth > 32) throw Error("depth_limit", "配方依赖超过深度限制");
        if (++nodes > 4096) throw Error("node_limit", "配方依赖超过节点限制");
        if (quantity < 1 || quantity > maxQuantity) throw Error("quantity_limit", "配方数量超出范围");
        const auto recipes = book.recipesFor(item);
        const auto own = consume(stock, item, quantity, true);
        if (!depth) targetFromInventory = own;
        const auto generated = consume(surplus, item, quantity - own);
        const auto remaining = quantity - own - generated;
        const bool cycle = path.contains(item.key());
        if (recipes.empty() || cycle) {
            const std::string source = cycle ? "cycle" : book.knownIngredients.contains(item.id) ? "raw" : "unknown";
            if (quantity != generated) {
                const auto [entry, inserted] = materials.try_emplace(item, nullptr, cJSON_Delete);
                if (inserted) {
                    entry->second = itemJson(item);
                    setNumber(*entry->second, "required", 0);
                    setNumber(*entry->second, "fromInventory", 0);
                    setNumber(*entry->second, "missing", 0);
                    set(*entry->second, "source", source);
                }
                cJSON& row = *entry->second;
                setNumber(row, "required", add(integerField(&row, "required"), quantity - generated));
                setNumber(row, "fromInventory", add(integerField(&row, "fromInventory"), own));
                setNumber(row, "missing", add(integerField(&row, "missing"), remaining));
                if (source == "cycle" || (source == "unknown" && stringField(&row, "source") != "cycle")) {
                    set(row, "source", source);
                }
            }
            if (remaining && source != "raw") warn(cycle ? "cycle_material" : "unknown_recipe", &item);
            return;
        }
        if (!remaining) return;
        path.insert(item.key());
        std::vector<std::string> recipeIds;
        Json options = array();
        for (const auto* recipe : recipes) {
            recipeIds.push_back(recipe->id);
            Json option = object();
            set(*option, "value", recipe->id);
            set(*option, "item", itemJson(recipe->output));
            set(*option, "recipeId", recipe->id);
            set(*option, "station", recipe->station);
            append(*options, std::move(option));
        }
        const auto key = "recipe:" + item.key(), selection = selected(key, recipeIds);
        scores.clear();
        const Recipe* recipe = recipes.front();
        Score best{true, true, INT64_MAX, INT64_MAX};
        for (const auto* candidate : recipes) {
            if (!selection.empty()) { if (candidate->id == selection) recipe = candidate; continue; }
            const auto score = recipeScore(*candidate, remaining, path, depth);
            if (score.rank() < best.rank()) { best = score; recipe = candidate; }
        }
        decide(key, "recipe", item, recipe->id, std::move(options));
        const auto batches = ceilDiv(remaining, recipe->outputCount);
        Json ingredientRows = array();
        path.insert(recipe->output.key());
        for (size_t index = 0; index < recipe->ingredients.size(); ++index) {
            const auto& ingredient = recipe->ingredients[index];
            const auto needed = multiply(ingredient.count, batches);
            const auto ingredientKey = "ingredient:" + recipe->id + ":" + std::to_string(index);
            auto choices = ingredient.choices;
            std::sort(choices.begin(), choices.end());
            std::vector<std::string> keys;
            Json ingredientOptions = array();
            for (const auto& choice : choices) {
                keys.push_back(choice.key());
                Json option = object();
                set(*option, "value", choice.key());
                set(*option, "item", itemJson(choice));
                append(*ingredientOptions, std::move(option));
            }
            const auto choiceSelection = selected(ingredientKey, keys);
            scores.clear();
            auto chosen = choices.front();
            Score bestChoice{true, true, INT64_MAX, INT64_MAX};
            int64_t bestAvailable = 0;
            for (const auto& choice : choices) {
                if (!choiceSelection.empty()) { if (choice.key() == choiceSelection) chosen = choice; continue; }
                const auto score = estimate(choice, needed, path, depth + 1);
                const auto ownCount = std::min(needed, available(choice));
                const auto rank = std::tie(score.blocked, score.cycle, score.missing);
                const auto bestRank = std::tie(bestChoice.blocked, bestChoice.cycle, bestChoice.missing);
                if (rank < bestRank || (rank == bestRank && ownCount > bestAvailable)) {
                    bestChoice = score; bestAvailable = ownCount; chosen = choice;
                }
            }
            decide(ingredientKey, "ingredient", recipe->output, chosen.key(), std::move(ingredientOptions));
            expand(chosen, needed, path, depth + 1);
            auto row = itemJson(chosen);
            setNumber(*row, "count", needed);
            append(*ingredientRows, std::move(row));
        }
        const auto produced = multiply(recipe->outputCount, batches);
        Json step = object();
        set(*step, "recipe", recipe->id);
        set(*step, "type", recipe->type);
        set(*step, "station", recipe->station);
        set(*step, "output", itemJson(recipe->output));
        setNumber(*step, "batches", batches);
        setNumber(*step, "produced", produced);
        set(*step, "ingredients", std::move(ingredientRows));
        append(*steps, std::move(step));
        if (produced > remaining) surplus[recipe->output] = add(surplus[recipe->output], produced - remaining);
        if (recipe->station != "campfire" && recipe->station != "soul_campfire" &&
            (recipe->type.find("furnace") != std::string::npos || recipe->type.find("smelt") != std::string::npos ||
                recipe->station == "furnace" || recipe->station == "blast_furnace" || recipe->station == "smoker"))
            warn("fuel_not_included");
    }
};

Json Crafting::plan(const Item& target, int64_t quantity, Ledger inventory, const Selections& selections) const {
    if (quantity < 1 || quantity > 1'000'000) return rejected("quantity_limit");
    try { return Calculation(*this, selections, std::move(inventory)).calculate(target, quantity); }
    catch (const Error& error) { return rejected(error.code); }
}

}
