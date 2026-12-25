#include "BlockMapper.h"
#include <algorithm>
#include <array>

namespace infinite::building {
namespace {
constexpr std::array<std::string_view, 16> colors{"white", "orange", "magenta", "light_blue", "yellow", "lime", "pink", "gray",
    "light_gray", "cyan", "purple", "blue", "brown", "green", "red", "black"};
constexpr std::array<std::string_view, 12> woods{"oak", "spruce", "birch", "jungle", "acacia", "dark_oak", "cherry", "mangrove", "bamboo", "crimson", "warped", "pale_oak"};
constexpr std::array<std::string_view, 86> knownJavaProperties{
    "age", "attached", "attachment", "axis", "berries", "bites", "bloom", "bottom", "can_summon", "candles", "charges",
    "conditional", "cracked", "crafting", "delay", "disarmed", "distance", "down", "drag", "dusted", "east", "eggs",
    "enabled", "extended", "eye", "face", "facing", "flower_amount", "half", "hanging", "has_book", "has_bottle_0",
    "has_bottle_1", "has_bottle_2", "has_record", "hatch", "honey_level", "in_wall", "instrument", "inverted", "layers",
    "leaves", "level", "lit", "locked", "mode", "moisture", "north", "note", "occupied", "ominous", "open",
    "orientation", "part", "persistent", "pickles", "power", "powered", "rotation", "sculk_sensor_phase", "shape",
    "short", "shrieking", "signal_fire", "slot_0_occupied", "slot_1_occupied", "slot_2_occupied", "slot_3_occupied",
    "slot_4_occupied", "slot_5_occupied", "snowy", "south", "stage", "thickness", "tilt", "top_slot_bit",
    "trial_spawner_state", "triggered", "type", "slab_type", "unstable", "up", "variant", "vertical_direction",
    "vertical_half", "waterlogged"};

bool hasOnlyKnownJavaProperties(const std::map<std::string, std::string>& properties) {
    for (const std::pair<const std::string, std::string>& entry : properties) {
        if (entry.first == "west") continue;
        if (std::ranges::find(knownJavaProperties, entry.first) == knownJavaProperties.end()) return false;
    }
    return true;
}

bool isModernAxisPillar(std::string_view leaf) {
    constexpr std::array<std::string_view, 14> pillars{
        "deepslate", "basalt", "polished_basalt", "bamboo_block", "ochre_froglight", "pearlescent_froglight",
        "verdant_froglight", "crimson_stem", "crimson_hyphae", "warped_stem", "warped_hyphae",
        "stripped_crimson_stem", "stripped_crimson_hyphae", "stripped_warped_stem"};
    if (leaf == "stripped_warped_hyphae" || leaf == "stripped_bamboo_block") return true;
    return std::ranges::find(pillars, leaf) != pillars.end();
}

bool isWoodFence(std::string_view leaf) {
    if (!leaf.ends_with("_fence")) return false;
    const std::string_view species = leaf.substr(0, leaf.size() - sizeof("_fence") + 1);
    return std::ranges::find(woods, species) != woods.end();
}

bool mapSmallFlower(std::string_view leaf, std::string& target) {
    if (leaf == "dandelion") { target = "yellow_flower"; return true; }
    if (leaf == "dead_bush") { target = "deadbush"; return true; }
    constexpr std::array<std::string_view, 11> flowers{
        "poppy", "blue_orchid", "allium", "azure_bluet", "red_tulip", "orange_tulip",
        "white_tulip", "pink_tulip", "oxeye_daisy", "cornflower", "lily_of_the_valley"};
    if (std::ranges::find(flowers, leaf) != flowers.end()) { target = std::string(leaf); return true; }
    return false;
}

int doublePlantAux(std::string_view leaf) {
    constexpr std::array<std::string_view, 6> plants{"sunflower", "lilac", "tall_grass", "large_fern", "rose_bush", "peony"};
    const auto found = std::ranges::find(plants, leaf);
    return found == plants.end() ? -1 : static_cast<int>(found - plants.begin());
}

void validateConnections(const std::map<std::string, std::string>& properties, bool wall) {
    for (const char* dir : {"north", "south", "east", "west"}) {
        const auto it = properties.find(dir);
        if (it == properties.end()) continue;
        if (wall) {
            if (it->second != "none" && it->second != "low" && it->second != "tall")
                throw Error("building_mapping", "墙体连接属性无效");
        } else if (it->second != "true" && it->second != "false") {
            throw Error("building_mapping", "连接布尔属性无效");
        }
    }
}
}

BlockMapper::Spec BlockMapper::wood(std::string_view leaf, const Properties& properties) const {
    if (leaf == "azalea_leaves" || leaf == "flowering_azalea_leaves") {
        allowed(properties, {"distance", "persistent", "waterlogged"});
        if (properties.contains("distance")) number(properties, "distance", 1, 7);
        const bool persistent = flag(properties, "persistent");
        Spec result{leaf == "flowering_azalea_leaves" ? "azalea_leaves_flowered" : "azalea_leaves",
            static_cast<uint16_t>(persistent ? 2 : 0), Phase::Structure, false, {}};
        if (flag(properties, "waterlogged")) result.warning = "树叶含水状态未写入";
        return result;
    }
    if (leaf.starts_with("stripped_")) {
        allowed(properties, {"axis"});
        const unsigned axis = properties.contains("axis") ? choice(properties, "axis", {"y", "x", "z"}) : 0;
        return {std::string(leaf), static_cast<uint16_t>(axis), Phase::Structure, false, {}};
    }
    const size_t separator = leaf.rfind('_');
    const std::string_view species = leaf.substr(0, separator);
    const std::string_view kind = leaf.substr(separator + 1);
    const std::array<std::string_view, 12>::const_iterator found = std::ranges::find(woods, species);
    if (found == woods.end()) unsupported("木材种类尚未支持 " + std::string(species));
    const uint16_t index = static_cast<uint16_t>(found - woods.begin());
    const bool classic = index < 6;
    Spec result{std::string(leaf), 0, Phase::Structure, false, {}};
    if (kind == "planks") {
        allowed(properties, {});
        if (classic) { result.identifier = "planks"; result.aux = index; }
        return result;
    }
    if (kind == "leaves") {
        allowed(properties, {"distance", "persistent", "waterlogged"});
        if (properties.contains("distance")) number(properties, "distance", 1, 7);
        const bool persistent = flag(properties, "persistent");
        if (flag(properties, "waterlogged")) result.warning = "树叶含水状态未写入";
        if (classic) {
            result.identifier = index < 4 ? "leaves" : "leaves2";
            result.aux = index < 4 ? index : index - 4;
            if (persistent) result.aux += 4;
        } else if (persistent) result.aux = 2;
        return result;
    }
    allowed(properties, {"axis"});
    const unsigned axis = choice(properties, "axis", {"y", "x", "z"});
    if (classic) {
        result.identifier = index < 4 ? "log" : "log2";
        result.aux = index < 4 ? index : index - 4;
        if (kind == "wood") result.aux += 12;
        else result.aux += static_cast<uint16_t>(axis * 4);
    } else result.aux = static_cast<uint16_t>(axis);
    return result;
}

BlockMapper::Spec BlockMapper::slab(std::string_view leaf, const Properties& properties) const {
    allowed(properties, {"type", "half", "slab_type", "vertical_half", "top_slot_bit", "waterlogged"});
    unsigned half = 0;
    if (properties.contains("type")) half = choice(properties, "type", {"bottom", "top", "double"});
    if (properties.contains("half")) {
        const unsigned legacyHalf = choice(properties, "half", {"bottom", "top"});
        if (properties.contains("type") && legacyHalf != half) unsupported("半砖类型与半高冲突");
        half = legacyHalf;
    }
    Spec result;
    uint16_t top = 8;
    std::string doubleIdentifier;
    const std::map<std::string, Slab, std::less<>>::const_iterator mapped = slabs.find(leaf);
    if (mapped != slabs.end()) {
        result.identifier = mapped->second.identifier;
        result.aux = mapped->second.aux;
        top = mapped->second.top;
        doubleIdentifier = mapped->second.doubleIdentifier;
    } else {
        const std::string_view species = leaf.substr(0, leaf.size() - sizeof("_slab") + 1);
        const std::array<std::string_view, 12>::const_iterator found = std::ranges::find(woods, species);
        if (found == woods.end()) unsupported("半砖种类尚未支持 " + std::string(leaf));
        const uint16_t index = static_cast<uint16_t>(found - woods.begin());
        if (index < 6) {
            result.identifier = "wooden_slab";
            result.aux = index;
            doubleIdentifier = "double_wooden_slab";
        } else {
            result.identifier = leaf;
            doubleIdentifier = std::string(species) + "_double_slab";
            top = 1;
        }
    }
    if (half == 1) result.aux += top;
    if (half == 2) result.identifier = doubleIdentifier;
    if (flag(properties, "waterlogged")) result.warning = "半砖含水状态未写入";
    return result;
}

BlockMapper::Spec BlockMapper::java(std::string leaf, const Properties& properties) const {
    if (leaf == "air" || leaf == "cave_air" || leaf == "void_air" || leaf == "structure_void" ||
        leaf == "piston_arm_collision" || leaf == "sticky_piston_arm_collision" || leaf == "cactus_flower") {
        allowed(properties, {});
        return {"", 0, Phase::Clear, false, {}};
    }
    if (leaf == "moving_piston" || leaf == "piston_head" || leaf == "light")
        return {"", 0, Phase::Clear, false, {}};
    if (properties.empty() && leaf != "redstone_wire" && leaf != "torch" && leaf != "soul_torch" && statefulNames.contains(leaf))
        return {leaf, 0, Phase::Structure, true, "旧建筑省略方块状态，保留目标默认状态"};
    if (leaf.ends_with("_planks") || leaf.ends_with("_log") || leaf.ends_with("_wood") || leaf.ends_with("_leaves")) {
        Spec result = wood(leaf, properties);
        if (!names.contains(result.identifier) && result.identifier.starts_with("pale_oak_"))
            result.identifier.replace(0, sizeof("pale_oak_") - 1, "birch_");
        if (!names.contains(result.identifier)) unsupported("方块尚无目标版本映射 " + leaf);
        return result;
    }
    if (leaf.ends_with("_slab")) return slab(leaf, properties);
    Spec result{leaf, 0, Phase::Structure, false, {}};
    const std::map<std::string, Alias, std::less<>>::const_iterator flat = aliases.find(leaf);
    if (flat != aliases.end())
        result = {flat->second.identifier, flat->second.aux, Phase::Structure, false, {}};
    for (const std::pair<std::string_view, std::string_view>& family : {
        std::pair<std::string_view, std::string_view>{"_concrete_powder", "concrete_powder"}, {"_stained_glass_pane", "stained_glass_pane"},
        {"_stained_glass", "stained_glass"}, {"_terracotta", "stained_hardened_clay"}, {"_concrete", "concrete"}, {"_carpet", "carpet"}, {"_wool", "wool"}}) {
        if (!leaf.ends_with(family.first)) continue;
        const std::string_view color = std::string_view(leaf).substr(0, leaf.size() - family.first.size());
        const std::array<std::string_view, 16>::const_iterator found = std::ranges::find(colors, color);
        if (found == colors.end()) continue;
        if (family.first == "_stained_glass_pane") {
            allowed(properties, {"waterlogged", "north", "south", "east", "west"});
            validateConnections(properties, false);
            flag(properties, "waterlogged");
        } else {
            allowed(properties, {});
        }
        return {std::string(family.second), static_cast<uint16_t>(found - colors.begin()),
            Phase::Structure, false, {}};
    }
    if (leaf == "grass" || leaf == "short_grass" || leaf == "fern" || leaf == "bush") {
        allowed(properties, {});
        result = {"tallgrass", static_cast<uint16_t>(leaf == "fern" ? 2 : 1), Phase::Attachment, true, {}};
    } else if (mapSmallFlower(leaf, result.identifier)) {
        allowed(properties, {});
        result.phase = Phase::Attachment;
        result.stateful = true;
    } else if (leaf == "grass_block" || leaf == "podzol" || leaf == "mycelium") {
        allowed(properties, {"snowy"});
        flag(properties, "snowy");
        if (leaf == "podzol") { result.identifier = "dirt"; result.aux = 2; }
    } else if (const int plant = doublePlantAux(leaf); plant >= 0) {
        allowed(properties, {"half"});
        const unsigned half = properties.contains("half") ? choice(properties, "half", {"lower", "upper"}) : 0;
        result = {"double_plant", static_cast<uint16_t>(plant | (half == 1 ? 8 : 0)),
            half == 1 ? Phase::DependentAttachment : Phase::Attachment, true, {}};
    } else if (leaf == "tall_seagrass") {
        allowed(properties, {"half"});
        if (properties.contains("half")) choice(properties, "half", {"lower", "upper"});
        result = {"seagrass", 0, Phase::Attachment, true, {}};
    } else if (leaf == "snow") {
        allowed(properties, {"layers"});
        const unsigned layers = properties.contains("layers") ? number(properties, "layers", 1, 8) : 1;
        result = {"snow_layer", static_cast<uint16_t>(layers - 1), Phase::Attachment, true, {}};
    } else if (leaf == "glass_pane" || leaf == "iron_bars" || leaf == "nether_brick_fence" || isWoodFence(leaf)) {
        allowed(properties, {"waterlogged", "north", "south", "east", "west"});
        validateConnections(properties, false);
        if (flag(properties, "waterlogged")) result.warning = "连接方块含水状态未写入";
        if (leaf == "oak_fence") result.identifier = "fence";
    } else if (leaf.ends_with("_wall") && names.contains(leaf)) {
        allowed(properties, {"waterlogged", "north", "south", "east", "west", "up"});
        validateConnections(properties, true);
        flag(properties, "up");
        if (flag(properties, "waterlogged")) result.warning = "墙体含水状态未写入";
    } else if (leaf == "anvil" || leaf == "chipped_anvil" || leaf == "damaged_anvil") {
        allowed(properties, {"facing"});
        const unsigned dir = properties.contains("facing") ? choice(properties, "facing", {"south", "west", "north", "east"}) : 0;
        const uint16_t damage = leaf == "chipped_anvil" ? 4 : (leaf == "damaged_anvil" ? 8 : 0);
        result = {"anvil", static_cast<uint16_t>(dir | damage), Phase::Gravity, true, {}};
    } else if (leaf == "note_block") {
        allowed(properties, {"instrument", "note", "powered"});
        if (properties.contains("note")) number(properties, "note", 0, 24);
        flag(properties, "powered");
        result = {"noteblock", 0, Phase::Structure, true, {}};
    } else if (leaf == "sugar_cane" || leaf == "cactus") {
        allowed(properties, {"age"});
        const unsigned age = properties.contains("age") ? number(properties, "age", 0, 15) : 0;
        result = {leaf == "sugar_cane" ? "reeds" : "cactus", static_cast<uint16_t>(age),
            leaf == "sugar_cane" ? Phase::Attachment : Phase::Structure, true, {}};
    } else if (leaf == "tripwire") {
        allowed(properties, {"attached", "disarmed", "east", "north", "powered", "south", "west"});
        flag(properties, "attached"); flag(properties, "disarmed"); flag(properties, "powered");
        validateConnections(properties, false);
        result = {"tripwire", 0, Phase::Attachment, true, {}};
    } else if (isModernAxisPillar(leaf) || leaf == "chain") {
        if (leaf == "chain") allowed(properties, {"axis", "waterlogged"});
        else allowed(properties, {"axis"});
        const unsigned axis = properties.contains("axis") ? choice(properties, "axis", {"y", "x", "z"}) : 0;
        result.aux = static_cast<uint16_t>(axis);
        if (leaf == "chain") {
            flag(properties, "waterlogged");
            result.phase = Phase::Attachment;
            result.stateful = true;
        }
    } else if (leaf == "lantern" || leaf == "soul_lantern") {
        allowed(properties, {"hanging", "waterlogged"});
        result.aux = flag(properties, "hanging") ? 1 : 0;
        flag(properties, "waterlogged");
        result.phase = Phase::Attachment;
        result.stateful = true;
    } else if (leaf == "campfire" || leaf == "soul_campfire") {
        allowed(properties, {"facing", "lit", "signal_fire", "waterlogged"});
        result.aux = static_cast<uint16_t>(choice(properties, "facing", {"south", "west", "north", "east"}));
        if (!flag(properties, "lit", true)) result.aux += 4;
        flag(properties, "signal_fire"); flag(properties, "waterlogged");
        result.phase = Phase::Attachment;
        result.stateful = true;
    } else if (leaf == "vine") {
        allowed(properties, {"east", "north", "south", "up", "west"});
        result.aux = static_cast<uint16_t>((flag(properties, "south") ? 1 : 0) | (flag(properties, "west") ? 2 : 0) |
            (flag(properties, "north") ? 4 : 0) | (flag(properties, "east") ? 8 : 0));
        flag(properties, "up");
        result.phase = Phase::Attachment;
        result.stateful = true;
    } else if (leaf == "farmland") {
        allowed(properties, {"moisture"});
        result.aux = properties.contains("moisture") ? static_cast<uint16_t>(number(properties, "moisture", 0, 7)) : 0;
        result.stateful = true;
    } else if (leaf == "composter") {
        allowed(properties, {"level"});
        result.aux = properties.contains("level") ? static_cast<uint16_t>(number(properties, "level", 0, 8)) : 0;
        result.stateful = true;
    } else if (leaf == "barrel") {
        allowed(properties, {"facing", "open"});
        result.aux = static_cast<uint16_t>(choice(properties, "facing", {"down", "up", "north", "south", "west", "east"}));
        flag(properties, "open");
        result.stateful = true;
    } else if (leaf == "shulker_box" || leaf.ends_with("_shulker_box")) {
        allowed(properties, {"facing"});
        if (leaf == "shulker_box") result.identifier = "undyed_shulker_box";
        if (leaf == "light_gray_shulker_box") result.identifier = "silver_shulker_box";
        result.aux = properties.contains("facing")
            ? static_cast<uint16_t>(choice(properties, "facing", {"down", "up", "north", "south", "west", "east"})) : 1;
        result.stateful = true;
    } else if (leaf == "redstone_wall_torch" || leaf == "redstone_torch") {
        if (leaf == "redstone_wall_torch") {
            allowed(properties, {"facing", "lit"});
            result.aux = static_cast<uint16_t>(choice(properties, "facing", {"east", "west", "south", "north"}) + 1);
        } else {
            allowed(properties, {"lit"});
            result.aux = 5;
        }
        result.identifier = flag(properties, "lit", true) ? "redstone_torch" : "unlit_redstone_torch";
        result.phase = Phase::Attachment;
        result.stateful = true;
    } else if (leaf == "end_rod") {
        allowed(properties, {"facing"});
        result.aux = static_cast<uint16_t>(choice(properties, "facing", {"down", "up", "south", "north", "east", "west"}));
        result.phase = Phase::Attachment;
        result.stateful = true;
    } else if (leaf == "command_block" || leaf == "repeating_command_block" || leaf == "chain_command_block") {
        allowed(properties, {"facing", "conditional"});
        const unsigned dir = properties.contains("facing") ? choice(properties, "facing", {"down", "up", "north", "south", "west", "east"}) : 2;
        result.aux = static_cast<uint16_t>(dir | (flag(properties, "conditional") ? 8 : 0));
        result.stateful = true;
    } else if (leaf.starts_with("potted_")) {
        allowed(properties, {});
        result = {"flower_pot", 0, Phase::Attachment, true, {}};
    } else if (leaf == "water_cauldron" || leaf == "lava_cauldron" || leaf == "powder_snow_cauldron") {
        allowed(properties, {"level"});
        result = {"cauldron", 0, Phase::Structure, true, {}};
    } else if (leaf == "spawner" || leaf == "dirt_path" || leaf == "rooted_dirt" || leaf == "slime_block" ||
        leaf == "nether_portal" || leaf == "jigsaw" || leaf == "bubble_column") {
        if (leaf == "spawner") result.identifier = "mob_spawner";
        else if (leaf == "dirt_path") result.identifier = "grass_path";
        else if (leaf == "rooted_dirt") result.identifier = "dirt";
        else if (leaf == "slime_block") result.identifier = "slime";
        else if (leaf == "nether_portal") result.identifier = "portal";
        else if (leaf == "jigsaw") result.identifier = "structure_block";
        else result = {"water", 0, Phase::Fluid, false, {}};
    } else if (leaf.ends_with("_door")) {
        allowed(properties, {"facing", "half", "hinge", "open", "powered"});
        const unsigned direction = choice(properties, "facing", {"south", "west", "north", "east"});
        const unsigned half = choice(properties, "half", {"lower", "upper"});
        const unsigned hinge = choice(properties, "hinge", {"left", "right"});
        const bool open = flag(properties, "open"), powered = flag(properties, "powered");
        if (leaf == "oak_door") result.identifier = "wooden_door";
        if (half == 1) {
            result.aux = static_cast<uint16_t>(8 + hinge);
            if (powered) result.aux += 2;
        } else {
            result.aux = static_cast<uint16_t>((direction + 1) % 4);
            if (open) result.aux += 4;
            if (hinge == 1) result.aux += 16;
        }
    } else if (leaf == "trapdoor" || leaf.ends_with("_trapdoor")) {
        allowed(properties, {"facing", "half", "open", "powered", "waterlogged"});
        result.aux = static_cast<uint16_t>(choice(properties, "facing", {"south", "north", "east", "west"}));
        if (choice(properties, "half", {"bottom", "top"}) == 1) result.aux += 4;
        if (flag(properties, "open")) result.aux += 8;
        flag(properties, "powered");
        if (leaf == "oak_trapdoor") result.identifier = "trapdoor";
        if (flag(properties, "waterlogged")) result.warning = "活板门含水状态未写入";
    } else if (leaf == "bed" || leaf.ends_with("_bed")) {
        allowed(properties, {"facing", "part", "occupied", "waterlogged"});
        if (leaf != "bed") {
            const std::string_view color = std::string_view(leaf).substr(0, leaf.size() - 4);
            if (std::ranges::find(colors, color) == colors.end()) unsupported("床的颜色无效");
            result.warning = "床的颜色需要方块实体数据，当前映射未保留颜色";
        }
        result.identifier = "bed";
        result.aux = static_cast<uint16_t>(choice(properties, "facing", {"south", "west", "north", "east"}));
        if (choice(properties, "part", {"foot", "head"}) == 1) result.aux += 8;
        flag(properties, "occupied");
        if (flag(properties, "waterlogged")) unsupported("床不支持含水状态");
    } else if (leaf == "rail" || leaf == "powered_rail" || leaf == "golden_rail" || leaf == "detector_rail" || leaf == "activator_rail") {
        allowed(properties, {"shape", "powered", "waterlogged"});
        result.aux = static_cast<uint16_t>(choice(properties, "shape", {"north_south", "east_west", "ascending_east", "ascending_west",
            "ascending_north", "ascending_south", "south_east", "south_west", "north_west", "north_east"}));
        const bool powered = flag(properties, "powered");
        if (leaf != "rail" && result.aux > 5) unsupported("动力轨道不支持弯道");
        if (leaf != "rail" && powered) result.aux += 8;
        if (leaf == "powered_rail") result.identifier = "golden_rail";
        if (flag(properties, "waterlogged")) result.warning = "轨道含水状态未写入";
    } else if (leaf == "lever" || leaf.ends_with("_button")) {
        allowed(properties, {"face", "facing", "powered"});
        const unsigned face = choice(properties, "face", {"ceiling", "floor", "wall"});
        const unsigned direction = choice(properties, "facing", {"east", "west", "south", "north"});
        if (face == 2) result.aux = static_cast<uint16_t>(direction + 1);
        else if (leaf == "lever") {
            constexpr std::array<std::array<uint16_t, 4>, 2> attachment{{{0, 0, 7, 7}, {6, 6, 5, 5}}};
            result.aux = attachment[face][direction];
        } else result.aux = static_cast<uint16_t>(face * 5);
        if (flag(properties, "powered")) result.aux += 8;
        if (leaf == "oak_button") result.identifier = "wooden_button";
    } else if (leaf == "standing_banner" || leaf == "wall_banner" || leaf.ends_with("_banner")) {
        const bool wall = leaf == "wall_banner" || leaf.ends_with("_wall_banner");
        result.identifier = wall ? "wall_banner" : "standing_banner";
        if (wall) {
            allowed(properties, {"facing"});
            result.aux = static_cast<uint16_t>(choice(properties, "facing", {"north", "south", "west", "east"}) + 2);
        } else {
            allowed(properties, {"rotation"});
            result.aux = static_cast<uint16_t>(number(properties, "rotation", 0, 15));
        }
        result.phase = Phase::Attachment;
        result.stateful = true;
    } else if (leaf == "wall_sign" || leaf == "standing_sign" || (leaf.ends_with("_sign") && !leaf.ends_with("_hanging_sign"))) {
        const bool wall = leaf == "wall_sign" || leaf.ends_with("_wall_sign");
        if (wall) {
            allowed(properties, {"facing", "waterlogged"});
            result.aux = static_cast<uint16_t>(choice(properties, "facing", {"north", "south", "west", "east"}) + 2);
        } else {
            allowed(properties, {"rotation", "waterlogged"});
            result.aux = static_cast<uint16_t>(number(properties, "rotation", 0, 15));
        }
        if (leaf != "wall_sign" && leaf != "standing_sign") {
            const size_t suffix = wall ? sizeof("_wall_sign") - 1 : sizeof("_sign") - 1;
            std::string species = leaf.substr(0, leaf.size() - suffix);
            if (species == "dark_oak") species = "darkoak";
            result.identifier = species + (wall ? "_wall_sign" : "_standing_sign");
            if (species == "oak") result.identifier = wall ? "wall_sign" : "standing_sign";
        }
        if (flag(properties, "waterlogged")) result.warning = "告示牌含水状态未写入";
    } else if (leaf == "fence_gate" || leaf.ends_with("_fence_gate")) {
        allowed(properties, {"facing", "in_wall", "open", "powered"});
        result.aux = static_cast<uint16_t>(choice(properties, "facing", {"south", "west", "north", "east"}));
        if (flag(properties, "open")) result.aux += 4;
        if (flag(properties, "in_wall")) result.aux += 8;
        if (flag(properties, "powered")) result.warning = "栅栏门供电状态由目标红石网络重新计算";
        if (leaf == "oak_fence_gate") result.identifier = "fence_gate";
        result.stateful = true;
    } else if (leaf == "hopper") {
        allowed(properties, {"facing", "enabled"});
        result.aux = static_cast<uint16_t>(choice(properties, "facing", {"down", "up", "north", "south", "west", "east"}));
        if (result.aux == 1) unsupported("漏斗不能朝上");
        if (!flag(properties, "enabled", true)) result.aux += 8;
        result.stateful = true;
    } else if (leaf == "dropper" || leaf == "dispenser" || leaf == "observer") {
        const char* powered = leaf == "observer" ? "powered" : "triggered";
        allowed(properties, {"facing", powered});
        result.aux = static_cast<uint16_t>(choice(properties, "facing", {"down", "up", "north", "south", "west", "east"}));
        if (flag(properties, powered)) result.aux += 8;
        result.stateful = true;
    } else if (leaf == "piston" || leaf == "sticky_piston") {
        allowed(properties, {"facing", "extended"});
        result.aux = static_cast<uint16_t>(choice(properties, "facing", {"down", "up", "north", "south", "west", "east"}));
        if (flag(properties, "extended")) result.warning = "活塞按收回状态放置，伸出状态由目标世界重新计算";
        result.stateful = true;
    } else if (leaf == "furnace" || leaf == "blast_furnace" || leaf == "smoker") {
        allowed(properties, {"facing", "lit"});
        result.aux = static_cast<uint16_t>(choice(properties, "facing", {"north", "south", "west", "east"}) + 2);
        if (flag(properties, "lit")) result.identifier = "lit_" + leaf;
        result.stateful = true;
    } else if (leaf == "chest" || leaf == "trapped_chest" || leaf == "ender_chest") {
        allowed(properties, {"facing", "type", "waterlogged"});
        result.aux = static_cast<uint16_t>(choice(properties, "facing", {"north", "south", "west", "east"}) + 2);
        if (leaf != "ender_chest") choice(properties, "type", {"single", "left", "right"});
        if (flag(properties, "waterlogged")) result.warning = "箱子含水状态未写入";
        result.stateful = true;
    } else if (leaf == "repeater") {
        allowed(properties, {"facing", "delay", "locked", "powered"});
        const unsigned direction = choice(properties, "facing", {"south", "west", "north", "east"});
        const unsigned delay = number(properties, "delay", 1, 4);
        result.identifier = flag(properties, "powered") ? "powered_repeater" : "unpowered_repeater";
        result.aux = static_cast<uint16_t>(direction + (delay - 1) * 4);
        flag(properties, "locked");
    } else if (leaf == "comparator") {
        allowed(properties, {"facing", "mode", "powered"});
        const unsigned direction = choice(properties, "facing", {"south", "west", "north", "east"});
        const unsigned mode = choice(properties, "mode", {"compare", "subtract"});
        const bool powered = flag(properties, "powered");
        result.identifier = powered ? "powered_comparator" : "unpowered_comparator";
        result.aux = static_cast<uint16_t>(direction + mode * 4);
        if (powered) result.aux += 8;
    } else if (leaf == "redstone_wire") {
        allowed(properties, {"power", "north", "south", "east", "west"});
        if (properties.contains("power")) result.aux = static_cast<uint16_t>(number(properties, "power", 0, 15));
        for (const char* direction : {"north", "south", "east", "west"}) {
            if (properties.contains(direction)) choice(properties, direction, {"none", "side", "up"});
        }
    } else if (leaf == "redstone_lamp") {
        allowed(properties, {"lit"});
        if (flag(properties, "lit")) result.identifier = "lit_redstone_lamp";
        result.stateful = true;
    } else if (leaf == "daylight_detector") {
        allowed(properties, {"inverted", "power"});
        if (flag(properties, "inverted")) result.identifier = "daylight_detector_inverted";
        if (properties.contains("power")) result.aux = static_cast<uint16_t>(number(properties, "power", 0, 15));
    } else if (leaf.ends_with("_pressure_plate")) {
        const bool weighted = leaf == "light_weighted_pressure_plate" || leaf == "heavy_weighted_pressure_plate";
        if (weighted) {
            allowed(properties, {"power"});
            result.aux = static_cast<uint16_t>(number(properties, "power", 0, 15));
        } else {
            allowed(properties, {"powered"});
            if (flag(properties, "powered")) result.aux = 15;
        }
        if (leaf == "oak_pressure_plate") result.identifier = "wooden_pressure_plate";
    } else if (leaf == "carved_pumpkin" || leaf == "jack_o_lantern" || leaf.ends_with("_glazed_terracotta")) {
        allowed(properties, {"facing"});
        result.aux = static_cast<uint16_t>(choice(properties, "facing", {"south", "west", "north", "east"}));
        if (leaf == "carved_pumpkin") result.identifier = "pumpkin";
        if (leaf == "jack_o_lantern") result.identifier = "lit_pumpkin";
        if (leaf == "light_gray_glazed_terracotta") result.identifier = "silver_glazed_terracotta";
    } else if (leaf.ends_with("_stairs")) {
        allowed(properties, {"facing", "half", "shape", "waterlogged"});
        if (leaf == "cobblestone_stairs") result.identifier = "stone_stairs";
        if (leaf == "stone_stairs") result.identifier = "normal_stone_stairs";
        if (leaf == "end_stone_brick_stairs") result.identifier = "end_brick_stairs";
        if (leaf == "prismarine_brick_stairs") result.identifier = "prismarine_bricks_stairs";
        result.aux = static_cast<uint16_t>(choice(properties, "facing", {"east", "west", "south", "north"}));
        if (choice(properties, "half", {"bottom", "top"}) == 1) result.aux += 4;
        if (properties.contains("shape")) choice(properties, "shape", {"straight", "inner_left", "inner_right", "outer_left", "outer_right"});
        if (flag(properties, "waterlogged")) result.warning = "楼梯含水状态未写入";
    } else if (leaf == "tripwire_hook") {
        allowed(properties, {"facing", "attached", "powered"});
        result.aux = static_cast<uint16_t>(choice(properties, "facing", {"south", "west", "north", "east"}));
        if (flag(properties, "attached")) result.aux += 4;
        if (flag(properties, "powered")) result.aux += 8;
    } else if (leaf == "water" || leaf == "lava") {
        allowed(properties, {"level"});
        if (properties.contains("level")) result.aux = static_cast<uint16_t>(number(properties, "level", 0, 15));
    } else if (leaf == "wheat" || leaf == "carrots" || leaf == "potatoes" || leaf == "pumpkin_stem" || leaf == "melon_stem" || leaf == "beetroots" || leaf == "nether_wart") {
        allowed(properties, {"age"});
        unsigned maximum = 7;
        if (leaf == "beetroots" || leaf == "nether_wart") maximum = 3;
        result.aux = static_cast<uint16_t>(number(properties, "age", 0, maximum));
        if (leaf == "beetroots") {
            constexpr std::array<uint16_t, 4> growth{0, 3, 4, 7};
            result.identifier = "beetroot";
            result.aux = growth[result.aux];
        }
        result.stateful = true;
        result.phase = Phase::Attachment;
    } else if (leaf == "hay_block" || leaf == "quartz_pillar" || leaf == "bone_block") {
        allowed(properties, {"axis"});
        const unsigned axis = choice(properties, "axis", {"y", "x", "z"});
        result.aux += static_cast<uint16_t>(axis * 4);
    } else if (leaf == "wall_torch" || leaf == "soul_wall_torch") {
        allowed(properties, {"facing"});
        result.identifier = leaf == "wall_torch" ? "torch" : "soul_torch";
        result.aux = static_cast<uint16_t>(choice(properties, "facing", {"east", "west", "south", "north"}) + 1);
    } else if (leaf == "torch" || leaf == "soul_torch") {
        allowed(properties, {});
        result.aux = 5;
    } else if (leaf == "ladder") {
        allowed(properties, {"facing", "waterlogged"});
        result.aux = static_cast<uint16_t>(choice(properties, "facing", {"north", "south", "west", "east"}) + 2);
        if (flag(properties, "waterlogged")) result.warning = "梯子含水状态未写入";
    } else if (!properties.empty()) {
        if (!hasOnlyKnownJavaProperties(properties)) unsupported("未支持的方块属性");
        if (properties.contains("facing") || properties.contains("face") || properties.contains("attachment") ||
            properties.contains("half") || properties.contains("part") || properties.contains("rotation") ||
            properties.contains("hanging")) {
            result.phase = Phase::Attachment;
            result.stateful = true;
        }
        result.warning = "Java 方块状态已按目标默认状态近似";
    }
    if (!names.contains(result.identifier) && result.identifier.starts_with("pale_oak_"))
        result.identifier.replace(0, sizeof("pale_oak_") - 1, "birch_");
    if (!names.contains(result.identifier)) unsupported("方块尚无目标版本映射 " + leaf);
    return result;
}

}
