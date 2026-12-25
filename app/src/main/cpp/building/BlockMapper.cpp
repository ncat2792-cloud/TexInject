#include "BlockMapper.h"
#include <charconv>
#include <cmath>

namespace infinite::building {
namespace {
bool token(std::string_view value) {
    if (value.empty()) return false;
    for (char character : value) {
        const bool letter = character >= 'a' && character <= 'z';
        const bool digit = character >= '0' && character <= '9';
        if (!letter && !digit && character != '_' && character != ':' && character != '-') return false;
    }
    return true;
}

void whitespace(std::string_view text, size_t& cursor) {
    while (cursor < text.size() && (text[cursor] == ' ' || text[cursor] == '\r' || text[cursor] == '\n' || text[cursor] == '\t')) ++cursor;
}

std::string readToken(std::string_view text, size_t& cursor) {
    whitespace(text, cursor);
    if (cursor == text.size()) throw Error("building_mapping", "方块属性截断");
    const bool quoted = text[cursor] == '"';
    if (quoted) ++cursor;
    const size_t begin = cursor;
    while (cursor < text.size()) {
        const char character = text[cursor];
        if ((quoted && character == '"') || (!quoted && (character == '=' || character == ',' || character == ']' || character == ' '))) break;
        ++cursor;
    }
    const std::string result(text.substr(begin, cursor - begin));
    if (quoted) {
        if (cursor == text.size()) throw Error("building_mapping", "方块属性引号未闭合");
        ++cursor;
    }
    if (!token(result)) throw Error("building_mapping", "方块属性标记无效");
    whitespace(text, cursor);
    return result;
}

void insert(std::map<std::string, std::string>& result, std::string key, std::string value) {
    if (key.starts_with("minecraft:")) key.erase(0, sizeof("minecraft:") - 1);
    if (!token(key) || !token(value) || !result.emplace(std::move(key), std::move(value)).second)
        throw Error("building_mapping", "方块属性重复或无效");
}
}

BlockMapper::BlockMapper(const cJSON& data) {
    const cJSON* registry = cJSON_GetObjectItemCaseSensitive(&data, "names");
    const cJSON* legacy = cJSON_GetObjectItemCaseSensitive(&data, "legacy");
    const cJSON* flat = cJSON_GetObjectItemCaseSensitive(&data, "flat");
    const cJSON* layers = cJSON_GetObjectItemCaseSensitive(&data, "slabs");
    const cJSON* stateful = cJSON_GetObjectItemCaseSensitive(&data, "stateful");
    if (!cJSON_IsArray(registry) || !cJSON_IsObject(legacy) || !cJSON_IsObject(flat) || !cJSON_IsObject(layers) || !cJSON_IsArray(stateful))
        throw Error("building_mapping", "方块映射表无效");
    for (const cJSON* entry = registry->child; entry; entry = entry->next) names.emplace(entry->valuestring);
    for (const cJSON* entry = stateful->child; entry; entry = entry->next) statefulNames.emplace(entry->valuestring);
    for (const cJSON* entry = legacy->child; entry; entry = entry->next) {
        unsigned id = 0;
        const std::string_view key = entry->string;
        const std::from_chars_result parsed = std::from_chars(key.data(), key.data() + key.size(), id);
        if (parsed.ec != std::errc{} || parsed.ptr != key.data() + key.size() || id > UINT16_MAX)
            throw Error("building_mapping", "旧方块映射 ID 无效");
        legacyNames.emplace(static_cast<uint16_t>(id), entry->valuestring);
    }
    for (const cJSON* entry = flat->child; entry; entry = entry->next)
        aliases.emplace(entry->string, Alias{cJSON_GetArrayItem(entry, 0)->valuestring, static_cast<uint16_t>(cJSON_GetArrayItem(entry, 1)->valueint)});
    for (const cJSON* entry = layers->child; entry; entry = entry->next)
        slabs.emplace(entry->string, Slab{cJSON_GetArrayItem(entry, 0)->valuestring, cJSON_GetArrayItem(entry, 1)->valuestring,
            static_cast<uint16_t>(cJSON_GetArrayItem(entry, 2)->valueint), static_cast<uint16_t>(cJSON_GetArrayItem(entry, 3)->valueint)});
}

void BlockMapper::unsupported(std::string_view message) {
    throw Error("building_mapping", std::string(message));
}

BlockMapper::Properties BlockMapper::properties(const Document::Block& block) {
    Properties result;
    if (block.states.empty()) return result;
    if (block.states.front() == '{') {
        const Json root = parse(block.states);
        const cJSON* values = root.get();
        if (cJSON_HasObjectItem(root.get(), "states")) {
            if (stringField(root.get(), "name") != block.identifier) unsupported("方块状态名称与记录不一致");
            values = cJSON_GetObjectItemCaseSensitive(root.get(), "states");
        }
        if (!cJSON_IsObject(values)) unsupported("原生方块状态需要对象");
        for (const cJSON* entry = values->child; entry; entry = entry->next) {
            std::string text;
            if (cJSON_IsString(entry)) text = entry->valuestring;
            else if (cJSON_IsBool(entry)) text = cJSON_IsTrue(entry) ? "true" : "false";
            else if (cJSON_IsNumber(entry) && entry->valuedouble >= 0 && entry->valuedouble <= UINT16_MAX && std::floor(entry->valuedouble) == entry->valuedouble)
                text = std::to_string(entry->valueint);
            else unsupported("原生方块属性需要标量");
            insert(result, entry->string, std::move(text));
        }
        return result;
    }
    const std::string_view text = block.states;
    if (text.front() != '[' || text.back() != ']') unsupported("方块状态需要方括号");
    size_t cursor = 1;
    whitespace(text, cursor);
    while (cursor < text.size() - 1) {
        const bool quoted = text[cursor] == '"';
        std::string key = readToken(text, cursor);
        if (cursor >= text.size() || (text[cursor] != '=' && !(quoted && text[cursor] == ':'))) unsupported("方块属性分隔符无效");
        ++cursor;
        insert(result, std::move(key), readToken(text, cursor));
        if (cursor == text.size() - 1) return result;
        if (cursor >= text.size() || text[cursor] != ',') unsupported("方块属性列表无效");
        ++cursor;
        whitespace(text, cursor);
        if (cursor == text.size() - 1) unsupported("方块属性列表有尾随分隔符");
    }
    return result;
}

void BlockMapper::allowed(const Properties& properties, std::initializer_list<std::string_view> keys) {
    for (const std::pair<const std::string, std::string>& entry : properties) {
        bool found = false;
        for (std::string_view key : keys) if (entry.first == key) found = true;
        if (!found) unsupported("未支持的方块属性 " + entry.first);
    }
}

bool BlockMapper::flag(const Properties& properties, const char* key, bool initial) {
    const Properties::const_iterator found = properties.find(key);
    if (found == properties.end()) return initial;
    if (found->second == "true" || found->second == "1") return true;
    if (found->second == "false" || found->second == "0") return false;
    unsupported("布尔方块属性无效");
}

unsigned BlockMapper::number(const Properties& properties, const char* key, unsigned minimum, unsigned maximum) {
    const Properties::const_iterator found = properties.find(key);
    if (found == properties.end()) unsupported("缺少方块属性 " + std::string(key));
    const std::string& text = found->second;
    unsigned value = 0;
    const std::from_chars_result parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || value < minimum || value > maximum)
        unsupported("数值方块属性无效 " + std::string(key));
    return value;
}

unsigned BlockMapper::choice(const Properties& properties, const char* key, std::initializer_list<std::string_view> values) {
    const Properties::const_iterator found = properties.find(key);
    if (found == properties.end()) unsupported("缺少方块属性 " + std::string(key));
    unsigned index = 0;
    for (std::string_view value : values) {
        if (found->second == value) return index;
        ++index;
    }
    unsupported("未知方块属性 " + std::string(key));
}

BlockMapper::Spec BlockMapper::map(const Document::Block& block) const {
    if (!block.identifier.empty() && block.identifier.front() >= '0' && block.identifier.front() <= '9') {
        unsigned id = 0;
        const std::string& text = block.identifier;
        const std::from_chars_result parsed = std::from_chars(text.data(), text.data() + text.size(), id);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || id > UINT16_MAX) unsupported("旧方块 ID 无效");
        return legacy(static_cast<uint16_t>(id), block.aux);
    }
    std::string leaf = block.identifier;
    if (leaf.starts_with("minecraft:")) leaf.erase(0, sizeof("minecraft:") - 1);
    if (!token(leaf) || leaf.find(':') != std::string::npos) unsupported("方块名称无效");
    const Properties values = properties(block);
    Spec result = block.native ? native(leaf, values, block.aux) : java(leaf, values);
    const std::string_view mapped = result.identifier;
    if (result.phase == Phase::Structure) result.phase = phase(mapped);
    if ((mapped.ends_with("_door") || mapped == "bed" || mapped.ends_with("_bed") || mapped == "double_plant") && (result.aux & 8U) != 0)
        result.phase = Phase::DependentAttachment;
    if (result.phase == Phase::Attachment || result.phase == Phase::DependentAttachment || mapped.find("command_block") != std::string_view::npos)
        result.stateful = true;
    if (!mapped.empty()) result.identifier = "minecraft:" + result.identifier;
    return result;
}

BlockMapper::Phase BlockMapper::phase(std::string_view leaf) {
    if (leaf.empty() || leaf == "air") return Phase::Clear;
    if (leaf == "water" || leaf == "flowing_water" || leaf == "lava" || leaf == "flowing_lava" || leaf == "bubble_column" || leaf == "powder_snow") return Phase::Fluid;
    if (leaf == "sand" || leaf == "red_sand" || leaf == "gravel" || leaf == "dragon_egg" || leaf == "scaffolding" || leaf == "pointed_dripstone" ||
        leaf == "concretepowder" || leaf == "concrete_powder" || leaf.ends_with("_concrete_powder") || leaf == "anvil" || leaf.ends_with("_anvil") ||
        leaf == "suspicious_sand" || leaf == "suspicious_gravel") return Phase::Gravity;
    for (std::string_view token : {"torch", "rail", "button", "lever", "ladder", "door"})
        if (leaf.find(token) != std::string_view::npos) return Phase::Attachment;
    for (std::string_view suffix : {"_bed", "_sign", "_banner", "_pressure_plate", "_sapling", "_flower", "_coral_fan", "_coral_wall_fan", "_roots", "_candle"})
        if (leaf.ends_with(suffix)) return Phase::Attachment;
    for (std::string_view name : {"waterlily", "lily_pad", "vine", "bed", "standing_sign", "standing_banner", "redstone_wire", "tripwire", "tripwire_hook", "reeds", "cake", "flower_pot", "skull",
        "end_rod", "double_plant", "bamboo", "bamboo_sapling", "cave_vines", "cave_vines_plant", "big_dripleaf", "big_dripleaf_stem", "kelp", "seagrass", "sea_pickle", "candle",
        "amethyst_cluster", "small_amethyst_bud", "medium_amethyst_bud", "large_amethyst_bud", "wither_rose", "spore_blossom", "daylight_detector", "daylight_detector_inverted",
        "powered_repeater", "unpowered_repeater", "powered_comparator", "unpowered_comparator"})
        if (leaf == name) return Phase::Attachment;
    return Phase::Structure;
}

BlockMapper::Spec BlockMapper::legacy(uint16_t id, uint16_t auxiliary) const {
    if (id == 0 || id == 36) return {"", 0, Phase::Clear, false, {}};
    const std::map<uint16_t, std::string>::const_iterator found = legacyNames.find(id);
    if (found == legacyNames.end()) unsupported("旧方块 ID 尚未支持 " + std::to_string(id));
    if (auxiliary > 15) unsupported("旧方块元数据超出四位范围");
    Spec result{found->second, auxiliary, Phase::Structure, false, {}};
    if (id == 140 && auxiliary != 0) {
        result.aux = 0;
        result.warning = "旧花盆内容需要方块实体数据，当前映射为空花盆";
    }
    if (id == 207) {
        if (auxiliary > 3) unsupported("旧甜菜生长值无效");
        constexpr std::array<uint16_t, 4> growth{0, 3, 4, 7};
        result.aux = growth[auxiliary];
    }
    result.phase = phase(result.identifier);
    result.stateful = result.phase == Phase::Attachment || result.identifier.find("command_block") != std::string::npos;
    if ((result.identifier.ends_with("_door") || result.identifier == "bed" || result.identifier == "double_plant") && (result.aux & 8U) != 0)
        result.phase = Phase::DependentAttachment;
    result.identifier = "minecraft:" + result.identifier;
    return result;
}

}
