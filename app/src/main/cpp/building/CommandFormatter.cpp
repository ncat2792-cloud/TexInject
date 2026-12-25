#include "CommandFormatter.h"
#include <algorithm>
#include <cctype>
#include "core/Json.h"

namespace infinite::building {
namespace {

std::string leaf(std::string_view identifier) {
    const size_t colon = identifier.rfind(':');
    std::string result(identifier.substr(colon == std::string_view::npos ? 0 : colon + 1));
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char value) {
        return static_cast<char>(std::tolower(value));
    });
    return result;
}

bool endsWith(std::string_view value, std::string_view suffix) {
    return value.size() >= suffix.size() && value.substr(value.size() - suffix.size()) == suffix;
}

std::string boolean(bool value) { return value ? "true" : "false"; }

std::string explicitStates(std::string_view identifier, uint16_t auxiliary) {
    const std::string name = leaf(identifier);
    std::string result(identifier);
    if (endsWith(name, "_hanging_sign")) {
        const uint16_t facing = auxiliary & 7U;
        if (facing > 5U) return {};
        result += " [\"attached_bit\"=" + boolean((auxiliary & 0x100U) != 0U);
        result += ",\"facing_direction\"=" + std::to_string(facing);
        result += ",\"ground_sign_direction\"=" + std::to_string((auxiliary >> 3U) & 15U);
        result += ",\"hanging\"=" + boolean((auxiliary & 0x80U) != 0U) + "]";
        return result;
    }
    if (name == "standing_sign" || endsWith(name, "_standing_sign"))
        return result + " [\"ground_sign_direction\"=" + std::to_string(auxiliary & 15U) + "]";
    if (name == "wall_sign" || endsWith(name, "_wall_sign")) {
        const uint16_t facing = auxiliary & 7U;
        if (facing > 5U) return {};
        return result + " [\"facing_direction\"=" + std::to_string(facing) + "]";
    }
    if (name == "fence_gate" || endsWith(name, "_fence_gate")) {
        constexpr const char* directions[]{"south", "west", "north", "east"};
        result += " [\"in_wall_bit\"=" + boolean((auxiliary & 8U) != 0U);
        result += ",\"minecraft:cardinal_direction\"=\"" + std::string(directions[auxiliary & 3U]) + "\"";
        result += ",\"open_bit\"=" + boolean((auxiliary & 4U) != 0U) + "]";
        return result;
    }
    if (endsWith(name, "_stairs")) {
        result += " [\"upside_down_bit\"=" + boolean((auxiliary & 4U) != 0U);
        result += ",\"weirdo_direction\"=" + std::to_string(auxiliary & 3U) + "]";
        return result;
    }
    if (endsWith(name, "_door") && !endsWith(name, "_trapdoor")) {
        constexpr const char* directions[]{"east", "south", "west", "north"};
        const bool upper = (auxiliary & 8U) != 0U;
        result += " [\"door_hinge_bit\"=" + boolean((auxiliary & (upper ? 1U : 16U)) != 0U);
        if (!upper) result += ",\"minecraft:cardinal_direction\"=\"" + std::string(directions[auxiliary & 3U]) + "\"";
        result += ",\"open_bit\"=" + boolean(!upper && (auxiliary & 4U) != 0U);
        result += ",\"upper_block_bit\"=" + boolean(upper) + "]";
        return result;
    }
    if (name == "trapdoor" || endsWith(name, "_trapdoor")) {
        constexpr const char* directions[]{"south", "north", "east", "west"};
        result += " [\"minecraft:cardinal_direction\"=\"" + std::string(directions[auxiliary & 3U]) + "\"";
        result += ",\"open_bit\"=" + boolean((auxiliary & 8U) != 0U);
        result += ",\"upside_down_bit\"=" + boolean((auxiliary & 4U) != 0U) + "]";
        return result;
    }
    return {};
}

}

std::string placementBlockArgument(std::string_view identifier, uint16_t auxiliary) {
    std::string result = explicitStates(identifier, auxiliary);
    if (!result.empty()) return result;
    result.assign(identifier);
    if (auxiliary != 0U) result += " " + std::to_string(auxiliary);
    return result;
}

}

namespace infinite::building {

std::string observedBlockArgument(std::string_view identifier, const cJSON* states) {
    if (!cJSON_IsObject(states)) throw Error("building_state", "原方块状态必须为对象");
    std::string values;
    bool first = true;
    for (const cJSON* item = states->child; item; item = item->next) {
        if (cJSON_IsNull(item)) continue;
        if (!first) values.push_back(',');
        first = false;
        values += "\"" + std::string(item->string) + "\"=";
        if (cJSON_IsBool(item)) values += cJSON_IsTrue(item) ? "true" : "false";
        else if (cJSON_IsNumber(item)) values += std::to_string(static_cast<int64_t>(item->valuedouble));
        else if (cJSON_IsString(item)) values += encode(item);
        else throw Error("building_state", "原方块状态无法转换为施工命令");
    }
    if (first) return std::string(identifier);
    return std::string(identifier) + " [" + values + "]";
}

}
