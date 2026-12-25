#include "DisplayNames.h"
#include <cassert>
#include <unordered_set>
#include <algorithm>
#include <set>
#include <sstream>
#include <vector>

namespace infinite {
namespace {

uint32_t decodeCodePoint(std::string_view text, size_t& index) {
    const unsigned char code = static_cast<unsigned char>(text[index++]);
    if (code < 0xc0) return code;
    const size_t extra = code < 0xe0 ? 1 : code < 0xf0 ? 2 : 3;
    if (index + extra > text.size()) return code;
    uint32_t decoded = code & (0x7f >> (extra + 1));
    for (size_t count = 0; count < extra; ++count) {
        const unsigned char cont = static_cast<unsigned char>(text[index + count]);
        if ((cont & 0xc0) != 0x80) return code;
        decoded = (decoded << 6) | (cont & 0x3f);
    }
    index += extra;
    return decoded;
}

std::string trim(const std::string& text) {
    size_t begin = text.size(), end = 0;
    for (size_t index = 0; index < text.size();) {
        const auto start = index;
        const uint32_t point = decodeCodePoint(text, index);
        const bool whitespace = (point >= 9 && point <= 13) || (point >= 28 && point <= 32) ||
            point == 0xa0 || point == 0x1680 || (point >= 0x2000 && point <= 0x200a) ||
            point == 0x2028 || point == 0x2029 || point == 0x202f || point == 0x205f || point == 0x3000;
        if (!whitespace) { begin = std::min(begin, start); end = index; }
    }
    return end ? text.substr(begin, end - begin) : "";
}

std::string normalize(const std::string& text) {
    std::string result;
    const auto input = trim(text);
    char previous = 0;
    for (auto ch : input) {
        if (ch >= 'A' && ch <= 'Z') {
            if ((previous >= 'a' && previous <= 'z') || (previous >= '0' && previous <= '9')) result += '_';
            result += static_cast<char>(ch + ('a' - 'A'));
        } else result += ch == '-' ? '_' : ch;
        previous = ch;
    }
    return result;
}

std::vector<std::string> tokens(const std::string& key) {
    std::vector<std::string> result;
    size_t begin = 0;
    while (begin < key.size()) {
        const auto end = key.find_first_of("._", begin);
        const auto token = key.substr(begin, end == std::string::npos ? end : end - begin);
        if (!token.empty()) result.push_back(token);
        begin = end == std::string::npos ? key.size() : end + 1;
    }
    return result;
}

std::string signature(const std::string& key) {
    auto parts = tokens(key);
    std::sort(parts.begin(), parts.end());
    std::string result;
    for (const auto& part : parts) { if (!result.empty()) result += '_'; result += part; }
    return result;
}

std::string entitySignature(const std::string& key) {
    std::string result;
    for (char character : key) {
        if (character >= 'a' && character <= 'z') result += character;
        if (character >= '0' && character <= '9') result += character;
    }
    return result;
}

template<class Table>
std::string get(const Table& table, const std::string& key) {
    const auto found = table.find(key);
    return found == table.end() ? "" : found->second;
}

bool valid(const std::string& id, int aux) {
    if (id.empty() || id.size() > 160 || aux < 0 || aux > 65535) return false;
    const auto colon = id.find(':');
    if (colon == 0 || colon == id.size() - 1) return false;
    for (size_t index = 0; index < id.size(); ++index) {
        const char ch = id[index];
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '.' || ch == '-') continue;
        if (ch == ':' && index == colon) continue;
        if (ch == '/' && (colon == std::string::npos || index > colon)) continue;
        return false;
    }
    return colon == std::string::npos || id.starts_with("minecraft:");
}

}

DisplayNames::DisplayNames(const cJSON& definitions, const cJSON& files) : rules(object()) {
    const cJSON* entries = cJSON_GetObjectItemCaseSensitive(&definitions, "entries");
    const cJSON* entityNames = cJSON_GetObjectItemCaseSensitive(&definitions, "entityNames");
    const cJSON* excluded = cJSON_GetObjectItemCaseSensitive(&definitions, "nonInventoryNeteaseNames");
    assert(cJSON_IsObject(entries) && cJSON_IsObject(entityNames) && cJSON_IsArray(excluded));
    for (const cJSON* value = entries->child; value; value = value->next) {
        assert(cJSON_IsString(value));
        const std::string_view key(value->string);
        Names& target = key.starts_with("b:") ? blocks : items;
        target.values.emplace(key.substr(2), value->valuestring);
    }
    for (const cJSON* value = entityNames->child; value; value = value->next) {
        assert(cJSON_IsString(value));
        entities.emplace(value->string, value->valuestring);
    }
    for (const cJSON* field = definitions.child; field; field = field->next) {
        if (field == entries || field == entityNames || field == excluded) continue;
        Json copy(cJSON_Duplicate(field, true), cJSON_Delete);
        if (!copy || !cJSON_AddItemToObject(rules.get(), field->string, copy.get())) throw std::bad_alloc();
        copy.release();
    }
    std::unordered_set<std::string> excludedNames;
    for (const cJSON* value = excluded->child; value; value = value->next) {
        assert(cJSON_IsString(value));
        excludedNames.emplace(value->valuestring);
    }
    std::set<std::string> collisions;
    for (const auto& [key, name] : entities) {
        const std::string id = entitySignature(key);
        const auto [entry, inserted] = canonicalEntities.emplace(id, name);
        if (!inserted && entry->second != name) collisions.insert(id);
    }
    for (const std::string& id : collisions) canonicalEntities.erase(id);
    assert(cJSON_IsArray(&files));
    for (const cJSON* file = files.child; file; file = file->next) {
        const cJSON* flag = cJSON_GetObjectItemCaseSensitive(file, "overlay");
        assert(cJSON_IsBool(flag));
        const bool overlay = cJSON_IsTrue(flag);
        std::istringstream input(stringField(file, "text"));
        std::string line;
        while (std::getline(input, line)) {
            if (line.starts_with("\xef\xbb\xbf")) line.erase(0, 3);
            const auto equal = line.find('=');
            if (equal == std::string::npos || equal == 0) continue;
            const auto key = line.substr(0, equal);
            const auto bare = key.ends_with(".name") ? key.substr(0, key.size() - 5) : key;
            if (overlay && excludedNames.contains(bare)) continue;
            auto name = line.substr(equal + 1);
            name = name.substr(0, name.find('\t'));
            // trimEnd preserves leading text from installed language files.
            const auto trimmed = trim(name);
            if (trimmed.empty()) continue;
            name.erase(name.rfind(trimmed) + trimmed.size());
            if (key == "itemGroup.name.potion") potionGroups["potion"] = name;
            if (key == "itemGroup.name.splashPotion") potionGroups["splash_potion"] = name;
            if (key == "itemGroup.name.lingeringPotion") potionGroups["lingering_potion"] = name;
            if (key.starts_with("potion.") && key.ends_with(".name")) {
                potions[normalize(key.substr(7, key.size() - 12))] = name;
                continue;
            }
            if (!key.starts_with("tile.") && !key.starts_with("item.")) continue;
            const auto id = key.substr(5, key.ends_with(".name") ? key.size() - 10 : std::string::npos);
            if (!key.ends_with(".name") && (id == "dyed" || id == "unbreakable" ||
                id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos)) continue;
            if (!trim(id).empty()) (key.starts_with("tile.") ? gameBlocks : gameItems).values[normalize(id)] = name;
        }
    }
    for (auto* names : {&blocks, &items, &gameBlocks, &gameItems}) index(*names);
}

std::string DisplayNames::alias(const char* table, const std::string& key) const {
    const cJSON* values = cJSON_GetObjectItemCaseSensitive(rules.get(), table);
    assert(cJSON_IsObject(values));
    return optionalString(values, key.c_str());
}

std::string DisplayNames::variant(const char* table, const std::string& family, int state) const {
    const cJSON* values = cJSON_GetObjectItemCaseSensitive(rules.get(), table);
    assert(cJSON_IsObject(values));
    const cJSON* variants = cJSON_GetObjectItemCaseSensitive(values, family.c_str());
    const cJSON* entry = cJSON_GetArrayItem(variants, state);
    if (!entry) return {};
    assert(cJSON_IsString(entry));
    return entry->valuestring;
}

std::string DisplayNames::canonical(std::string key) const {
    auto name = normalize(key);
    std::replace(name.begin(), name.end(), '.', '_');
    for (size_t begin = 0; begin < name.size();) {
        const auto end = name.find('_', begin);
        if (name.substr(begin, end == std::string::npos ? end : end - begin) == "silver") {
            name.replace(begin, 6, "light_gray");
            begin += 10;
        } else begin = end == std::string::npos ? name.size() : end + 1;
    }
    if (name.starts_with("stained_hardened_clay_")) name = name.substr(22) + "_terracotta";
    else if (name == "hardened_clay") name = "terracotta";
    const std::pair<const char*, const char*> coralPrefixes[] = {
        {"coral_fan_dead_", "fan_dead"}, {"coral_fan_", "fan"}, {"coral_block_", "block"}, {"coral_", "coral"}};
    for (const auto& [prefix, kind] : coralPrefixes) {
        if (!name.starts_with(prefix)) continue;
        auto color = name.substr(std::char_traits<char>::length(prefix));
        const bool fan = std::string_view(kind).starts_with("fan");
        const bool dead = std::string_view(kind) == "fan_dead" || (!fan && color.ends_with("_dead"));
        if (fan && color.ends_with("_fan")) color.resize(color.size() - 4);
        if (!fan && color.ends_with("_dead")) color.resize(color.size() - 5);
        const auto mapped = alias("coralColorNames", color);
        name = std::string(dead ? "dead_" : "") + (mapped.empty() ? color : mapped) + "_coral";
        if (fan) name += "_fan";
        if (std::string_view(kind) == "block") name += "_block";
        break;
    }
    const std::pair<const char*, const char*> woodPrefixes[] = {{"sapling_", "sapling"}, {"planks_", "planks"},
        {"leaves2_", "leaves"}, {"leaves_", "leaves"}, {"wooden_slab_", "slab"}, {"log_", "log"},
        {"wood_stripped_", "stripped"}, {"wood_", "wood"}};
    for (const auto& [prefix, kind] : woodPrefixes) {
        if (!name.starts_with(prefix)) continue;
        auto wood = name.substr(std::char_traits<char>::length(prefix));
        if (wood == "big_oak") wood = "dark_oak";
        name = std::string_view(kind) == "stripped" ? "stripped_" + wood + "_wood" : wood + "_" + kind;
        break;
    }
    if (name.starts_with("darkoak_")) name = "dark_oak_" + name.substr(8);
    if (name.starts_with("big_oak_")) name = "dark_oak_" + name.substr(8);
    if (name.ends_with("_wall_fan")) name = name.substr(0, name.size() - 9) + "_fan";
    if (name.ends_with("_wall_sign")) name = name.substr(0, name.size() - 10) + "_standing_sign";
    if (name == "wall_sign") name = "standing_sign";
    if (name.ends_with("_double_slab")) name = name.substr(0, name.size() - 12) + "_slab";
    if (name.starts_with("lit_")) name.erase(0, 4);
    const auto mapped = alias("canonicalExactAliases", name);
    return signature(mapped.empty() ? name : mapped);
}

void DisplayNames::index(Names& names) const {
    for (const bool canonicalIndex : {true, false}) {
        auto& target = canonicalIndex ? names.canonical : names.signature;
        std::set<std::string> ambiguous;
        for (const auto& [key, value] : names.values) {
            const auto id = canonicalIndex ? canonical(key) : signature(key);
            if (id.empty()) continue;
            const auto [found, inserted] = target.emplace(id, value);
            if (!inserted && found->second != value) ambiguous.insert(id);
        }
        for (const auto& key : ambiguous) target.erase(key);
    }
}

std::string DisplayNames::lookup(const std::string& key, bool block) const {
    const auto normalized = normalize(key);
    if (normalized.empty()) return "";
    for (const auto* names : {block ? &gameBlocks : &gameItems, block ? &blocks : &items}) {
        auto value = get(names->values, normalized);
        if (!value.empty()) return value;
        value = get(names->canonical, canonical(normalized));
        if (!value.empty()) return value;
        value = get(names->signature, signature(normalized));
        if (!value.empty()) return value;
    }
    return "";
}

std::string DisplayNames::blockOrItem(const std::string& key) const {
    const auto block = lookup(key, true);
    return block.empty() ? lookup(key, false) : block;
}

std::string DisplayNames::localizedBlock(const std::string& key) const {
    const auto mapped = alias("blockNameAliases", key);
    const auto name = blockOrItem(mapped);
    return name.empty() ? blockOrItem(key) : name;
}

std::string DisplayNames::blockKey(const std::string& identifier, bool aliases) const {
    auto key = normalize(identifier);
    const auto colon = key.rfind(':');
    if (colon != std::string::npos) key.erase(0, colon + 1);
    key = key.substr(0, key.find_first_of("[{;|@"));
    if (aliases) { const auto mapped = alias("blockNameAliases", key); if (!mapped.empty()) key = mapped; }
    if (key.starts_with("tile.")) key.erase(0, 5);
    if (key.starts_with("block.")) key.erase(0, 6);
    if (key.ends_with(".name")) key.resize(key.size() - 5);
    if (aliases) { const auto mapped = alias("blockNameAliases", key); if (!mapped.empty()) key = mapped; }
    return key;
}

std::string DisplayNames::legacyItemKey(const std::string& key) const {
    const auto mapped = alias("itemLanguageAliases", key);
    if (!mapped.empty()) return mapped;
    if (key.ends_with("_spawn_egg") && key.size() > 10) {
        auto entity = key.substr(0, key.size() - 10);
        if (entity == "evoker") entity = "evocation_illager";
        if (entity == "tropical_fish") entity = "tropicalfish";
        return "spawn_egg.entity." + entity;
    }
    if ((key.starts_with("music_disc_") && key.size() > 11) || (key.starts_with("record_") && key.size() > 7)) return "record";
    if (key == "bamboo_raft") return "boat.bamboo";
    if (key == "bamboo_chest_raft") return "chest_boat.bamboo";
    for (const std::string kind : {"chest_boat", "boat"}) {
        const auto suffix = "_" + kind;
        if (!key.ends_with(suffix) || key.size() <= suffix.size()) continue;
        auto wood = key.substr(0, key.size() - suffix.size());
        if (wood == "dark_oak") wood = "big_oak";
        return kind + "." + wood;
    }
    return "";
}

std::string DisplayNames::entity(std::string identifier) const {
    constexpr std::string_view vanilla = "minecraft:";
    if (identifier.find(':') != identifier.npos) {
        if (!identifier.starts_with(vanilla)) return {};
        identifier.erase(0, vanilla.size());
    }
    identifier = trim(identifier);
    constexpr std::string_view prefix = "entity.";
    constexpr std::string_view suffix = ".name";
    if (identifier.starts_with(vanilla)) identifier.erase(0, vanilla.size());
    if (identifier.starts_with(prefix)) identifier.erase(0, prefix.size());
    if (identifier.ends_with(suffix)) identifier.resize(identifier.size() - suffix.size());
    std::string key = normalize(identifier);
    const auto exact = entities.find(key);
    if (exact != entities.end()) return exact->second;
    std::replace(key.begin(), key.end(), '_', '.');
    const auto dotted = entities.find(key);
    if (dotted != entities.end()) return dotted->second;
    return get(canonicalEntities, entitySignature(key));
}

std::string DisplayNames::variantName(const std::string& raw, int aux) const {
    constexpr int maximumLegacyState = 15;
    constexpr int slabMaterialMask = 7;
    if (aux > maximumLegacyState) return {};
    const std::string state = blockOrItem(variant("legacyStateLanguageKeys", raw, aux));
    if (!state.empty()) return state;
    if (raw == "skull") {
        const cJSON* keys = cJSON_GetObjectItemCaseSensitive(rules.get(), "legacySkullItemKeys");
        assert(cJSON_IsArray(keys));
        const cJSON* key = cJSON_GetArrayItem(keys, aux);
        if (key) {
            assert(cJSON_IsString(key));
            return lookup(key->valuestring, false);
        }
    }
    std::string family = alias("legacySlabFamilyAliases", raw);
    if (family.empty()) family = raw;
    return lookup(variant("legacySlabLanguageKeys", family, aux & slabMaterialMask), true);
}

std::string DisplayNames::block(const std::string& identifier, int aux) const {
    if (identifier.find(':') != identifier.npos && !identifier.starts_with("minecraft:")) return {};
    const std::string raw = blockKey(identifier, false);
    if (raw.empty()) return {};
    const std::string state = variantName(raw, aux);
    if (!state.empty()) return state;
    std::string key = blockKey(identifier, true);
    const std::string label = localizedBlock(key);
    if (!label.empty() || key.find('.') == key.npos) return label;
    std::replace(key.begin(), key.end(), '.', '_');
    return localizedBlock(key);
}

std::string DisplayNames::item(const std::string& identifier, int aux) const {
    if (!valid(identifier, aux)) return "";
    const auto raw = blockKey(identifier, false);
    if (raw.empty()) return "";
    if (raw == "potion" || raw == "splash_potion" || raw == "lingering_potion") {
        const auto effect = alias("potionEffectsByAux", std::to_string(aux));
        const auto suffix = raw == "potion" ? "" : raw == "splash_potion" ? ".splash" : ".linger";
        const auto name = effect.empty() ? "" : get(potions, normalize(effect + suffix));
        if (!name.empty()) return name;
        const auto group = get(potionGroups, raw);
        if (!group.empty()) return group;
        return raw == "potion" ? "药水" : raw == "splash_potion" ? "喷溅药水" : "滞留药水";
    }
    const std::pair<const char*, const char*> variantTables[] = {{"bed", "bedColorLanguageKeys"},
        {"boat", "legacyBoatWoodLanguageKeys"}, {"chest_boat", "legacyBoatWoodLanguageKeys"},
        {"dye", "legacyDyeLanguageKeys"}, {"banner", "legacyBannerLanguageKeys"}};
    for (const auto& [family, table] : variantTables) {
        if (raw != family) continue;
        const cJSON* values = cJSON_GetObjectItemCaseSensitive(rules.get(), table);
        assert(cJSON_IsArray(values));
        const cJSON* entry = cJSON_GetArrayItem(values, aux);
        if (!entry) continue;
        assert(cJSON_IsString(entry));
        const std::string key = raw + "." + entry->valuestring;
        const auto name = lookup(key, false);
        if (!name.empty()) return name;
    }
    if (raw == "emptymap" && (aux == 0 || aux == 2)) {
        const auto name = lookup(aux == 0 ? "emptyMap" : "emptyLocatorMap", false);
        if (!name.empty()) return name;
    }
    if (raw == "arrow" && aux >= 6 && aux <= 47) {
        const auto name = lookup("tipped_arrow", false);
        if (!name.empty()) return name;
    }
    const std::string state = variantName(raw, aux);
    if (!state.empty()) return state;
    const auto key = blockKey(identifier, true);
    auto flat = key;
    std::replace(flat.begin(), flat.end(), '.', '_');
    auto name = lookup(raw, false);
    if (!name.empty()) return name;
    name = lookup(legacyItemKey(raw), false);
    if (!name.empty()) return name;
    name = lookup(key, false);
    if (!name.empty()) return name;
    name = localizedBlock(key);
    return name.empty() ? localizedBlock(flat) : name;
}

}
