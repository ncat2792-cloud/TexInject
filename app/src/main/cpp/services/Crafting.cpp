#include "CraftingJson.h"
#include "InventorySnapshot.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <tuple>

namespace infinite {
namespace crafting {
Json array() {
    Json result(cJSON_CreateArray(), cJSON_Delete);
    if (!result) throw std::bad_alloc();
    return result;
}
void append(cJSON& array, Json item) {
    if (!item || !cJSON_AddItemToArray(&array, item.get())) throw std::bad_alloc();
    item.release();
}
void set(cJSON& object, const char* field, Json value) {
    if (!value) throw std::bad_alloc();
    const bool stored = cJSON_GetObjectItemCaseSensitive(&object, field) != nullptr
        ? cJSON_ReplaceItemInObjectCaseSensitive(&object, field, value.get())
        : cJSON_AddItemToObject(&object, field, value.get());
    if (!stored) throw std::bad_alloc();
    value.release();
}
void set(cJSON& object, const char* field, const std::string& value) {
    set(object, field, Json(cJSON_CreateString(value.c_str()), cJSON_Delete));
}
void setNumber(cJSON& object, const char* field, int64_t value) {
    set(object, field, Json(cJSON_CreateNumber(value), cJSON_Delete));
}
void setBool(cJSON& object, const char* field, bool value) {
    set(object, field, Json(cJSON_CreateBool(value), cJSON_Delete));
}
Json rejected(const std::string& error) {
    Json result = object();
    setBool(*result, "ready", false);
    set(*result, "error", error);
    return result;
}
Json itemJson(const Crafting::Item& item) {
    Json result = object();
    set(*result, "id", item.id);
    setNumber(*result, "aux", item.aux);
    return result;
}
bool matches(const Crafting::Item& wanted, const Crafting::Item& actual) {
    return wanted.id == actual.id && (wanted.aux == -1 || wanted.aux == actual.aux);
}

}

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

cJSON& field(cJSON& object, const char* key) {
    cJSON* entry = cJSON_GetObjectItemCaseSensitive(&object, key);
    assert(entry);
    return *entry;
}
Item readItem(const cJSON& value) {
    return {stringField(&value, "id"), static_cast<int>(integerField(&value, "aux"))};
}

std::string lower(std::string text) {
    for (auto& byte : text) if (byte >= 'A' && byte <= 'Z') byte += 'a' - 'A';
    return text;
}

std::string trim(const std::string& text) {
    size_t first = 0, last = 0;
    for (size_t offset = 0; offset < text.size();) {
        const auto begin = offset++;
        while (offset < text.size() && (static_cast<unsigned char>(text[offset]) & 0xc0) == 0x80) ++offset;
        if (!blank(std::string_view(text).substr(begin, offset - begin))) {
            if (last == 0) first = begin;
            last = offset;
        }
    }
    return text.substr(first, last - first);
}

bool stringArgument(const cJSON* arguments, int index, int low, int high) {
    const auto* value = cJSON_GetArrayItem(arguments, index);
    if (!cJSON_IsString(value)) return false;
    const auto size = textLength(value->valuestring);
    return size >= static_cast<size_t>(low) && size <= static_cast<size_t>(high);
}
bool numberArgument(const cJSON* arguments, int index, int low, int high) {
    const auto* value = cJSON_GetArrayItem(arguments, index);
    return cJSON_IsNumber(value) && value->valuedouble >= low && value->valuedouble <= high &&
        std::floor(value->valuedouble) == value->valuedouble;
}
}

std::string Crafting::Item::key() const { return id + "@" + std::to_string(aux); }

Crafting::Crafting(const cJSON& document)
    : sourceVersion(stringField(&document, "sourceVersion")), sourceCount(static_cast<int>(integerField(&document, "sourceRecipeCount"))) {
    if (integerField(&document, "schema") != 1) throw Error("recipe_schema", "内置配方版本不受支持");
    const auto readCatalogItem = [](const cJSON& row) -> Item {
        return {stringField(&row, "id"), static_cast<int>(integerField(&row, "aux"))};
    };
    const cJSON* aliasRows = cJSON_GetObjectItemCaseSensitive(&document, "aliases");
    const cJSON* recipeRows = cJSON_GetObjectItemCaseSensitive(&document, "recipes");
    assert(cJSON_IsArray(aliasRows) && cJSON_IsArray(recipeRows));
    for (const cJSON* row = aliasRows->child; row; row = row->next) {
        const cJSON* output = cJSON_GetObjectItemCaseSensitive(row, "output");
        assert(cJSON_IsObject(output));
        const Item from = readCatalogItem(*row);
        const Item to = readCatalogItem(*output);
        if (from.aux == -1) renamed.emplace(from.id, to.id);
        else aliases.emplace(from, to);
    }
    for (const cJSON* row = recipeRows->child; row; row = row->next) {
        const cJSON* output = cJSON_GetObjectItemCaseSensitive(row, "output");
        const cJSON* ingredients = cJSON_GetObjectItemCaseSensitive(row, "ingredients");
        assert(cJSON_IsObject(output) && cJSON_IsArray(ingredients));
        Recipe recipe{stringField(row, "id"), stringField(row, "type"), stringField(row, "station"),
            readCatalogItem(*output), integerField(output, "count"), {}};
        for (const cJSON* ingredient = ingredients->child; ingredient; ingredient = ingredient->next) {
            Ingredient entry{integerField(ingredient, "count"), {}};
            const cJSON* choices = cJSON_GetObjectItemCaseSensitive(ingredient, "choices");
            assert(cJSON_IsArray(choices));
            for (const cJSON* choice = choices->child; choice; choice = choice->next) {
                Item item = readCatalogItem(*choice);
                knownIngredients.insert(item.id);
                items.insert(item);
                entry.choices.push_back(std::move(item));
            }
            recipe.ingredients.push_back(std::move(entry));
        }
        items.insert(recipe.output);
        byId.emplace(recipe.id, recipes.size());
        byOutput[recipe.output.id].push_back(recipes.size());
        byStation[recipe.station].push_back(recipes.size());
        recipes.push_back(std::move(recipe));
    }
    for (auto* index : {&byOutput, &byStation}) for (auto& [name, rows] : *index)
        std::sort(rows.begin(), rows.end(), [&](auto first, auto second) { return recipes[first].id < recipes[second].id; });
}

Item Crafting::canonical(std::string id, int aux) const {
    id = lower(trim(id));
    if (id.find(':') == std::string::npos) id = "minecraft:" + id;
    const Item item{id, aux};
    const auto exact = aliases.find(item);
    if (exact != aliases.end()) return exact->second;
    const auto alias = renamed.find(id);
    return alias == renamed.end() ? item : Item{alias->second, aux};
}

std::vector<const Crafting::Recipe*> Crafting::recipesFor(const Item& item) const {
    std::vector<const Recipe*> result;
    const auto found = byOutput.find(item.id);
    if (found != byOutput.end()) for (auto index : found->second)
        if (matches(item, recipes[index].output)) result.push_back(&recipes[index]);
    return result;
}

Json Crafting::summary(const Recipe& recipe) const {
    Json result = object();
    set(*result, "id", recipe.id);
    set(*result, "type", recipe.type);
    set(*result, "station", recipe.station);
    set(*result, "output", itemJson(recipe.output));
    setNumber(*result, "outputCount", recipe.outputCount);
    return result;
}
Json Crafting::detail(const Recipe& recipe) const {
    Json result = summary(recipe);
    Json ingredients = array();
    for (const Ingredient& ingredient : recipe.ingredients) {
        Json choices = array();
        for (const Item& item : ingredient.choices) append(*choices, itemJson(item));
        Json row = object();
        setNumber(*row, "count", ingredient.count);
        set(*row, "choices", std::move(choices));
        append(*ingredients, std::move(row));
    }
    set(*result, "ingredients", std::move(ingredients));
    return result;
}
Json Crafting::info() const {
    Json stations = object();
    for (const auto& [name, rows] : byStation) setNumber(*stations, name.c_str(), rows.size());
    Json result = object();
    set(*result, "sourceVersion", sourceVersion);
    setNumber(*result, "recipeCount", byId.size());
    setNumber(*result, "sourceRecipeCount", sourceCount);
    setNumber(*result, "excludedRecipeCount", sourceCount - static_cast<int64_t>(recipes.size()));
    set(*result, "stations", std::move(stations));
    return result;
}

namespace {
std::string itemLabel(const Item& item, const DisplayNames& names) {
    const int variant = item.aux == -1 ? 0 : item.aux;
    std::string label = names.item(item.id, variant);
    if (label.empty()) {
        label = item.id.substr(item.id.find(':') + 1);
        std::replace(label.begin(), label.end(), '_', ' ');
    }
    if (item.aux == -1) label += "（不限附加值）";
    return label;
}

struct Target {
    bool exact;
    std::string name;
    std::string key;
    std::string recipe;
};
}

Json Crafting::targets(const std::string& query, const DisplayNames& names) const {
    constexpr size_t pageLimit = 80;
    const std::string filter = lower(trim(query));
    std::set<Item> seen;
    std::vector<Target> hits;
    for (const Recipe& recipe : recipes) {
        const Item& item = recipe.output;
        if (!seen.insert(item).second) continue;
        const std::string label = itemLabel(item, names);
        const std::string normalized = lower(label);
        const std::string key = item.key();
        if (normalized.find(filter) == normalized.npos && key.find(filter) == key.npos) continue;
        const std::string shortId = item.id.substr(item.id.find(':') + 1);
        const bool exact = filter == normalized || filter == item.id || filter == shortId;
        hits.push_back({exact, label, key, recipe.id});
    }
    std::sort(hits.begin(), hits.end(), [](const Target& left, const Target& right) {
        if (left.exact != right.exact) return left.exact;
        return std::tie(left.name, left.key) < std::tie(right.name, right.key);
    });
    Json result = object();
    cJSON_AddNumberToObject(result.get(), "total", hits.size());
    cJSON* items = cJSON_AddArrayToObject(result.get(), "targets");
    for (size_t index = 0; index < std::min(hits.size(), pageLimit); ++index) {
        const Target& hit = hits[index];
        Json row = object();
        setString(row.get(), "name", hit.name);
        setString(row.get(), "key", hit.key);
        setString(row.get(), "recipe", hit.recipe);
        cJSON_AddItemToArray(items, row.release());
    }
    return result;
}

void Crafting::describeOptions(cJSON& decision, const DisplayNames& names) const {
    set(decision, "subject", itemLabel(readItem(field(decision, "subjectItem")), names));
    const bool ingredient = stringField(&decision, "kind") == "ingredient";
    for (cJSON* option = field(decision, "options").child; option; option = option->next) {
        if (ingredient) {
            set(*option, "name", itemLabel(readItem(field(*option, "item")), names));
            continue;
        }
        const Recipe& recipe = recipes[byId.at(stringField(option, "recipeId"))];
        std::string label;
        for (const Ingredient& input : recipe.ingredients) {
            if (!label.empty()) label += " + ";
            label += itemLabel(input.choices.front(), names);
            if (input.choices.size() > 1) label += "等";
            label += " ×" + std::to_string(input.count);
        }
        set(*option, "name", label + " → " + itemLabel(recipe.output, names) + " ×" + std::to_string(recipe.outputCount));
    }
}

Json Crafting::checklist(const cJSON& request, const cJSON& snapshot, const DisplayNames& names) const {
    const std::string recipeId = stringField(&request, "recipe");
    const std::map<std::string, size_t>::const_iterator target = byId.find(recipeId);
    if (target == byId.end()) throw Error("invalid_selection", "目标配方已失效，请重新搜索");
    const int64_t quantity = integerField(&request, "quantity");
    const cJSON* selected = cJSON_GetObjectItemCaseSensitive(&request, "selections");
    if (!cJSON_IsObject(selected)) throw Error("invalid_selection", "配方选项格式无效");
    Selections choices;
    for (const cJSON* entry = selected->child; entry; entry = entry->next) {
        if (!cJSON_IsString(entry)) throw Error("invalid_selection", "配方选项格式无效");
        choices.emplace(entry->string, entry->valuestring);
    }
    const bool applied = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(&snapshot, "ready"));
    Ledger stock;
    if (applied) {
        const cJSON* entries = cJSON_GetObjectItemCaseSensitive(&snapshot, "items");
        for (const cJSON* row = entries->child; row; row = row->next) {
            const Item item = canonical(stringField(row, "id"), integerField(row, "aux"));
            stock[item] += integerField(row, "count");
        }
    }
    Json result = plan(recipes[target->second].output, quantity, std::move(stock), choices);
    if (!cJSON_IsTrue(&field(*result, "ready"))) return result;
    setBool(*result, "inventoryApplied", applied);
    set(*result, "sourceVersion", sourceVersion);
    setNumber(*result, "recipeCount", recipes.size());
    if (applied) {
        set(*result, "worldId", stringField(&snapshot, "worldId"));
        setNumber(*result, "dimension", integerField(&snapshot, "dimension"));
    } else set(*result, "inventoryError", stringField(&snapshot, "error"));
    for (const char* section : {"materials", "leftovers", "inventoryUsed"}) {
        for (cJSON* row = field(*result, section).child; row; row = row->next) {
            set(*row, "name", itemLabel(readItem(*row), names));
        }
    }
    for (cJSON* step = field(*result, "steps").child; step; step = step->next) {
        set(*step, "name", itemLabel(readItem(field(*step, "output")), names));
        for (cJSON* input = field(*step, "ingredients").child; input; input = input->next) {
            set(*input, "name", itemLabel(readItem(*input), names));
        }
    }
    for (cJSON* decision = field(*result, "decisions").child; decision; decision = decision->next) {
        describeOptions(*decision, names);
    }
    for (cJSON* warning = field(*result, "warnings").child; warning; warning = warning->next) {
        const cJSON* item = cJSON_GetObjectItemCaseSensitive(warning, "item");
        if (item) set(*warning, "name", itemLabel(readItem(*item), names));
    }
    return result;
}

Json Crafting::fromSnapshot(const Item& target, int quantity, const std::string& snapshot) const {
    Json arguments = array();
    append(*arguments, Json(cJSON_CreateString("summarizeInventory"), cJSON_Delete));
    append(*arguments, Json(cJSON_CreateString(snapshot.c_str()), cJSON_Delete));
    Json inventory = InventorySnapshot::query("summarizeInventory", arguments.get());
    if (!cJSON_IsTrue(&field(*inventory, "ready"))) return rejected("invalid_snapshot");
    Ledger stock;
    for (const cJSON* row = field(*inventory, "totals").child; row; row = row->next) {
        const Item raw = readItem(*row);
        const Item item = canonical(raw.id, raw.aux);
        if (item.id.size() > 180 || !InventorySnapshot::validIdentifier(item.id)) return rejected("invalid_item");
        stock[item] += integerField(row, "count");
    }
    Json result = plan(target, quantity, std::move(stock));
    if (!cJSON_IsTrue(&field(*result, "ready"))) return result;
    for (const char* key : {"leftovers", "inventoryUsed", "decisions"}) {
        cJSON_DeleteItemFromObjectCaseSensitive(result.get(), key);
    }
    for (cJSON* step = field(*result, "steps").child; step; step = step->next) {
        cJSON_DeleteItemFromObjectCaseSensitive(step, "type");
        cJSON_DeleteItemFromObjectCaseSensitive(step, "ingredients");
    }
    Json warnings = array();
    for (const cJSON* row = field(*result, "warnings").child; row; row = row->next) {
        append(*warnings, Json(cJSON_CreateString(stringField(row, "code").c_str()), cJSON_Delete));
    }
    set(*result, "warnings", std::move(warnings));
    return result;
}

bool Crafting::supports(std::string_view name) {
    return name == "requestRecipeCatalog" || name == "requestRecipeById" || name == "requestStationRecipes" ||
        name == "requestItemRecipes" || name == "requestCraftingPlan" || name == "requestRecipeUses" || name == "requestCatalogSearch";
}

bool Crafting::validArguments(std::string_view name, const cJSON* args) {
    if (name == "requestRecipeCatalog") return cJSON_IsArray(args) && cJSON_GetArraySize(args) == 1;
    if (name == "requestRecipeById") return cJSON_GetArraySize(args) == 2 && stringArgument(args, 1, 1, 192);
    if (name == "requestStationRecipes") return cJSON_GetArraySize(args) == 4 && stringArgument(args, 1, 1, 64) &&
        numberArgument(args, 2, 0, 4096) && numberArgument(args, 3, 1, 32);
    if (name == "requestCatalogSearch") return cJSON_GetArraySize(args) == 4 && stringArgument(args, 1, 0, 100) &&
        numberArgument(args, 2, 0, INT32_MAX) && numberArgument(args, 3, 1, 64);
    if (!stringArgument(args, 1, 1, 160) || !numberArgument(args, 2, 0, 65535)) return false;
    if (!InventorySnapshot::validIdentifier(cJSON_GetArrayItem(args, 1)->valuestring)) return false;
    if (name == "requestItemRecipes") return cJSON_GetArraySize(args) == 3;
    if (name == "requestCraftingPlan") return cJSON_GetArraySize(args) == 5 && numberArgument(args, 3, 1, 1'000'000) && stringArgument(args, 4, 0, 32 * 1024);
    return name == "requestRecipeUses" && cJSON_GetArraySize(args) == 5 && numberArgument(args, 3, 0, INT32_MAX) && numberArgument(args, 4, 1, 64);
}

Json Crafting::query(std::string_view name, const cJSON* args, const DisplayNames& names) const {
    if (name == "requestRecipeCatalog") return info();
    if (name == "requestRecipeById") {
        const auto found = byId.find(cJSON_GetArrayItem(args, 1)->valuestring);
        return found == byId.end() ? Json(cJSON_CreateNull(), cJSON_Delete) : detail(recipes[found->second]);
    }
    if (name == "requestStationRecipes") {
        const auto found = byStation.find(cJSON_GetArrayItem(args, 1)->valuestring);
        if (found == byStation.end()) return rejected("unknown_station");
        Json page = array();
        const int offset = cJSON_GetArrayItem(args, 2)->valueint;
        const int limit = cJSON_GetArrayItem(args, 3)->valueint;
        const size_t end = std::min(found->second.size(), static_cast<size_t>(offset) + static_cast<size_t>(limit));
        for (size_t index = static_cast<size_t>(offset); index < end; ++index)
            append(*page, summary(recipes[found->second[index]]));
        Json result = object();
        setBool(*result, "ready", true);
        setNumber(*result, "total", found->second.size());
        set(*result, "recipes", std::move(page));
        return result;
    }
    if (name == "requestCatalogSearch") {
        const std::string text = lower(trim(cJSON_GetArrayItem(args, 1)->valuestring));
        const int offset = cJSON_GetArrayItem(args, 2)->valueint;
        const int limit = cJSON_GetArrayItem(args, 3)->valueint;
        // Search uses numeric aux ordering, while ledger and decision keys use legacy string ordering.
        std::vector<Item> ordered(items.begin(), items.end());
        std::sort(ordered.begin(), ordered.end(), [](const Item& first, const Item& second) {
            return std::tie(first.id, first.aux) < std::tie(second.id, second.aux);
        });
        Json page = array();
        int total = 0;
        for (const Item& item : ordered) {
            const std::string display = names.item(item.id, item.aux);
            if (item.id.find(text) == std::string::npos && lower(display).find(text) == std::string::npos) continue;
            if (total++ < offset || cJSON_GetArraySize(page.get()) >= limit) continue;
            Json row = itemJson(item);
            set(*row, "name", display);
            append(*page, std::move(row));
        }
        Json result = object();
        setNumber(*result, "total", total);
        set(*result, "items", std::move(page));
        return result;
    }
    const Item target = canonical(cJSON_GetArrayItem(args, 1)->valuestring, cJSON_GetArrayItem(args, 2)->valueint);
    if (name == "requestCraftingPlan")
        return fromSnapshot(target, cJSON_GetArrayItem(args, 3)->valueint, cJSON_GetArrayItem(args, 4)->valuestring);
    if (name == "requestItemRecipes") {
        Json rows = array();
        for (const Recipe& recipe : recipes) {
            if (recipe.output != target) continue;
            Json row = detail(recipe);
            cJSON_DeleteItemFromObjectCaseSensitive(row.get(), "output");
            append(*rows, std::move(row));
        }
        Json result = object();
        set(*result, "sourceVersion", sourceVersion);
        set(*result, "output", itemJson(target));
        set(*result, "recipes", std::move(rows));
        return result;
    }
    const auto usesTarget = [&target](const Recipe& recipe) {
        for (const Ingredient& ingredient : recipe.ingredients) {
            for (const Item& item : ingredient.choices) if (matches(item, target)) return true;
        }
        return false;
    };
    Json rows = array();
    const int offset = cJSON_GetArrayItem(args, 3)->valueint;
    const int limit = cJSON_GetArrayItem(args, 4)->valueint;
    int total = 0;
    for (const Recipe& recipe : recipes) {
        if (!usesTarget(recipe)) continue;
        if (total++ < offset || cJSON_GetArraySize(rows.get()) >= limit) continue;
        Json row = summary(recipe);
        cJSON_DeleteItemFromObjectCaseSensitive(row.get(), "type");
        append(*rows, std::move(row));
    }
    Json result = object();
    setNumber(*result, "total", total);
    set(*result, "recipes", std::move(rows));
    return result;
}

}
