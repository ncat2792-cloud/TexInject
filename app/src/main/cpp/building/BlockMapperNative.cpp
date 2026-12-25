#include "BlockMapper.h"
#include <array>

namespace infinite::building {

unsigned BlockMapper::nativeDirection(const Properties& properties) {
    const bool legacy = properties.contains("direction"), cardinal = properties.contains("cardinal_direction");
    if (legacy == cardinal) unsupported("方块方向需要唯一的 direction 或 cardinal_direction");
    if (legacy) return number(properties, "direction", 0, 3);
    const std::string& value = properties.at("cardinal_direction");
    if (!value.empty() && value.front() >= '0' && value.front() <= '9')
        return number(properties, "cardinal_direction", 0, 3);
    return choice(properties, "cardinal_direction", {"east", "south", "west", "north"});
}

BlockMapper::Spec BlockMapper::native(std::string leaf, const Properties& properties, uint16_t auxiliary) const {
    if (leaf == "air" || leaf == "cave_air" || leaf == "void_air" || leaf == "structure_void" ||
        leaf == "allow" || leaf == "deny" || leaf == "border_block" ||
        leaf == "light_block" || leaf.starts_with("light_block_"))
        return {"", 0, Phase::Clear, false, {}};
    if (leaf == "grass") leaf = "grass_block";
    else if (leaf == "stone_block_slab") leaf = "stone_slab";
    else if (leaf == "double_stone_block_slab") leaf = "double_stone_slab";
    else if (leaf == "nether_portal") leaf = "portal";
    else if (leaf == "jigsaw") leaf = "structure_block";
    else if (leaf == "impulse_command_block" || leaf == "commandblock" || leaf == "control") leaf = "command_block";
    else if (leaf == "repeatingcommandblock") leaf = "repeating_command_block";
    else if (leaf == "chaincommandblock") leaf = "chain_command_block";
    if (leaf.starts_with("darkoak_") && leaf != "darkoak_wall_sign" && leaf != "darkoak_standing_sign")
        leaf.replace(0, sizeof("darkoak_") - 1, "dark_oak_");
    if (leaf == "dark_oak_wall_sign") leaf = "darkoak_wall_sign";
    if (leaf == "dark_oak_standing_sign") leaf = "darkoak_standing_sign";
    if (properties.empty()) {
        if (!names.contains(leaf)) unsupported("原生方块尚无目标版本映射 " + leaf);
        const bool stateful = statefulNames.contains(leaf);
        return {std::move(leaf), auxiliary, Phase::Structure, stateful, {}};
    }
    Spec result{leaf, auxiliary, Phase::Structure, false, {}};
    if (leaf.ends_with("_log") || leaf == "log" || leaf == "log2" || leaf.ends_with("_wood") || leaf == "hay_block" || leaf == "bone_block") {
        allowed(properties, {"pillar_axis"});
        const unsigned axis = choice(properties, "pillar_axis", {"y", "x", "z"});
        if (leaf == "log" || leaf == "log2" || leaf == "hay_block" || leaf == "bone_block") {
            result.aux = static_cast<uint16_t>((auxiliary & 3U) + axis * 4);
        } else {
            Properties javaProperties{{"axis", properties.at("pillar_axis")}};
            result = java(leaf, javaProperties);
        }
    } else if (leaf.ends_with("_door")) {
        allowed(properties, {"direction", "cardinal_direction", "door_hinge_bit", "open_bit", "upper_block_bit"});
        constexpr std::array<const char*, 4> facing{"east", "south", "west", "north"};
        const unsigned direction = nativeDirection(properties);
        const Properties canonical{{"facing", facing[direction]}, {"half", flag(properties, "upper_block_bit") ? "upper" : "lower"},
            {"hinge", flag(properties, "door_hinge_bit") ? "right" : "left"}, {"open", flag(properties, "open_bit") ? "true" : "false"}};
        result = java(leaf, canonical);
    } else if (leaf == "trapdoor" || leaf.ends_with("_trapdoor")) {
        allowed(properties, {"direction", "cardinal_direction", "open_bit", "upside_down_bit"});
        result.aux = static_cast<uint16_t>(nativeDirection(properties));
        if (flag(properties, "upside_down_bit")) result.aux += 4;
        if (flag(properties, "open_bit")) result.aux += 8;
        if (leaf == "oak_trapdoor") result.identifier = "trapdoor";
    } else if (leaf.ends_with("_stairs")) {
        allowed(properties, {"weirdo_direction", "upside_down_bit"});
        result.aux = static_cast<uint16_t>(number(properties, "weirdo_direction", 0, 3));
        if (flag(properties, "upside_down_bit")) result.aux += 4;
    } else if (leaf == "tripwire_hook") {
        allowed(properties, {"direction", "attached_bit", "powered_bit"});
        result.aux = static_cast<uint16_t>(number(properties, "direction", 0, 3));
        if (flag(properties, "attached_bit")) result.aux += 4;
        if (flag(properties, "powered_bit")) result.aux += 8;
    } else if (leaf == "rail" || leaf == "golden_rail" || leaf == "detector_rail" || leaf == "activator_rail") {
        allowed(properties, {"rail_direction", "rail_data_bit"});
        const unsigned maximum = leaf == "rail" ? 9 : 5;
        result.aux = static_cast<uint16_t>(number(properties, "rail_direction", 0, maximum));
        const bool powered = flag(properties, "rail_data_bit");
        if (leaf != "rail" && powered) result.aux += 8;
    } else if (leaf == "standing_sign" || leaf.ends_with("_standing_sign")) {
        allowed(properties, {"ground_sign_direction"});
        result.aux = static_cast<uint16_t>(number(properties, "ground_sign_direction", 0, 15));
    } else if (leaf == "wall_sign" || leaf.ends_with("_wall_sign") || leaf == "ladder") {
        allowed(properties, {"facing_direction"});
        const Properties::const_iterator facing = properties.find("facing_direction");
        if (facing == properties.end()) unsupported("缺少方块属性 facing_direction");
        const std::string& direction = facing->second;
        if (!direction.empty() && direction.front() >= '0' && direction.front() <= '9')
            result.aux = static_cast<uint16_t>(number(properties, "facing_direction", 2, 5));
        else result.aux = static_cast<uint16_t>(choice(properties, "facing_direction", {"north", "south", "west", "east"}) + 2);
    } else if (leaf == "command_block" || leaf == "repeating_command_block" || leaf == "chain_command_block") {
        allowed(properties, {"facing_direction", "conditional_bit"});
        const unsigned direction = properties.contains("facing_direction") ? number(properties, "facing_direction", 0, 5) : 0;
        result.aux = static_cast<uint16_t>(direction | (flag(properties, "conditional_bit") ? 8 : 0));
        result.stateful = true;
    } else if (leaf == "barrel") {
        allowed(properties, {"facing_direction", "open_bit"});
        result.aux = static_cast<uint16_t>(number(properties, "facing_direction", 0, 5));
        flag(properties, "open_bit");
        result.stateful = true;
    } else if (leaf == "observer" || leaf == "hopper" || leaf == "chest" || leaf == "trapped_chest" || leaf == "ender_chest" ||
        leaf == "furnace" || leaf == "blast_furnace" || leaf == "smoker" || leaf == "piston" || leaf == "sticky_piston" ||
        leaf == "dropper" || leaf == "dispenser") {
        const unsigned direction = number(properties, "facing_direction", 0, 5);
        if (leaf == "observer") {
            allowed(properties, {"facing_direction", "powered_bit"});
            result.aux = static_cast<uint16_t>(direction);
            if (flag(properties, "powered_bit")) result.aux += 8;
        } else if (leaf == "hopper") {
            allowed(properties, {"facing_direction", "toggle_bit"});
            if (direction == 1) unsupported("漏斗不能朝上");
            result.aux = static_cast<uint16_t>(direction);
            if (flag(properties, "toggle_bit")) result.aux += 8;
        } else if (leaf == "furnace" || leaf == "blast_furnace" || leaf == "smoker") {
            allowed(properties, {"facing_direction", "lit_bit"});
            result.aux = static_cast<uint16_t>(direction);
            const bool lit = flag(properties, "lit_bit");
            if (direction >= 2 && lit) result.identifier = "lit_" + leaf;
            if (direction < 2) result.warning = "保留原生熔炉的垂直朝向与方块类型";
        } else {
            allowed(properties, {"facing_direction"});
            if ((leaf == "chest" || leaf == "trapped_chest" || leaf == "ender_chest") && direction < 2)
                unsupported("箱子需要水平方向");
            result.aux = static_cast<uint16_t>(direction);
        }
        result.stateful = true;
    } else if (leaf == "quartz_block" && properties.contains("chisel_type")) {
        allowed(properties, {"chisel_type", "pillar_axis"});
        const std::string& kind = properties.at("chisel_type");
        if (kind == "default") result.aux = 0;
        else if (kind == "chiseled") result.aux = 1;
        else if (kind == "smooth") result.aux = 3;
        else if (kind == "lines") {
            const unsigned axis = properties.contains("pillar_axis") ? choice(properties, "pillar_axis", {"y", "x", "z"}) : 0;
            result.aux = static_cast<uint16_t>(2 + axis * 4);
        } else unsupported("原生石英类型无效");
    } else if (leaf == "composter" && properties.contains("composter_fill_level")) {
        allowed(properties, {"composter_fill_level"});
        result.aux = static_cast<uint16_t>(number(properties, "composter_fill_level", 0, 8));
        result.stateful = true;
    } else if (leaf == "wheat" || leaf == "carrots" || leaf == "potatoes" || leaf == "beetroot" || leaf == "pumpkin_stem" || leaf == "melon_stem") {
        allowed(properties, {"growth"});
        result.aux = static_cast<uint16_t>(number(properties, "growth", 0, 7));
        result.stateful = true;
        result.phase = Phase::Attachment;
    } else if (leaf == "water" || leaf == "flowing_water" || leaf == "lava" || leaf == "flowing_lava") {
        allowed(properties, {"liquid_depth"});
        result.aux = static_cast<uint16_t>(number(properties, "liquid_depth", 0, 15));
    } else if (names.contains(result.identifier)) {
        if (properties.contains("facing_direction")) {
            result.aux = static_cast<uint16_t>(number(properties, "facing_direction", 0, 5));
        }
        result.stateful = true;
        result.warning = "原生方块状态已按目标默认状态近似";
    } else {
        unsupported("原生方块尚无目标版本映射 " + leaf);
    }
    if (!names.contains(result.identifier)) unsupported("原生方块尚无目标版本映射 " + leaf);
    return result;
}

}
