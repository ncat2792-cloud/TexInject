#pragma once

#include <cstdint>
#include <string>
#include <algorithm>
#include <initializer_list>
#include <string_view>

namespace infinite::harvest {

using Names = std::initializer_list<std::string_view>;

enum class Drops { Unbreakable, RequiresTool, Hand, Special };

struct Rule {
    Drops drops;
    std::string_view tool = "none";
    std::string_view tier = "none";
};

struct Tool {
    std::string_view kind = "none";
    std::string_view tier = "none";
};

inline bool matches(std::string_view name, Names choices) {
    return std::find(choices.begin(), choices.end(), name) != choices.end();
}

inline bool containsAny(std::string_view name, Names fragments) {
    for (std::string_view part : fragments)
        if (name.find(part) != name.npos) return true;
    return false;
}

inline Tool toolFor(std::string_view id) {
    constexpr std::string_view vanilla = "minecraft:";
    if (!id.starts_with(vanilla)) return {};
    id.remove_prefix(vanilla.size());
    if (id == "shears") return {"shears"};
    const size_t split = id.find('_');
    if (split == id.npos) return {};
    const std::string_view kind = id.substr(split + 1);
    if (!matches(kind, {"pickaxe", "axe", "shovel", "hoe", "sword"})) return {};
    const std::string_view tier = id.substr(0, split);
    if (tier == "wooden") return {kind, "wood"};
    if (tier == "golden") return {kind, "gold"};
    if (matches(tier, {"stone", "iron", "diamond", "netherite"})) return {kind, tier};
    return {};
}

inline std::string_view pickaxeTier(std::string_view name) {
    if (matches(name, {"ancient_debris", "obsidian", "crying_obsidian", "ender_chest", "netherite_block"}))
        return "diamond";
    if (containsAny(name, {"diamond_ore", "emerald_ore", "gold_ore", "redstone_ore"}) ||
        matches(name, {"diamond_block", "emerald_block"})) return "iron";
    if (containsAny(name, {"iron_ore", "copper_ore", "lapis_ore"}) ||
        matches(name, {"raw_iron_block", "raw_copper_block"})) return "stone";
    return "wood";
}

inline bool woodenConstruction(std::string_view name) {
    if (!containsAny(name, {"button", "pressure_plate", "slab", "stairs", "sign", "mosaic", "bamboo_block"}))
        return false;
    for (std::string_view family : {"acacia_", "birch_", "cherry_", "dark_oak_", "darkoak_", "jungle_", "mangrove_",
             "oak_", "pale_oak_", "spruce_", "bamboo_", "crimson_", "warped_", "wooden_"}) {
        if (name.starts_with(family)) return true;
    }
    return false;
}

inline Rule ruleFor(std::string_view name) {
    const size_t separator = name.find(':');
    if (separator != name.npos) name.remove_prefix(separator + 1);
    name = name.substr(0, name.find_first_of("[{;|@"));
    if (name.starts_with("tile.")) name.remove_prefix(5);
    if (name.starts_with("block.")) name.remove_prefix(6);
    if (name.ends_with(".name")) name.remove_suffix(5);
    if (matches(name, {"bedrock", "barrier", "end_portal", "end_gateway", "allow", "deny", "light_block",
                        "info_update", "info_update2", "reserved6", "structure_void"})) return {Drops::Unbreakable};
    if (containsAny(name, {"_ore", "stone", "deepslate", "basalt", "netherrack", "terracotta", "bricks", "concrete",
                "quartz", "prismarine", "amethyst", "calcite", "tuff"}) ||
        matches(name, {"ancient_debris", "obsidian", "crying_obsidian", "ender_chest", "magma", "furnace",
                "blast_furnace", "smoker", "anvil", "chipped_anvil", "damaged_anvil", "hopper", "dispenser", "dropper",
                "observer", "piston", "sticky_piston", "cauldron", "bell", "spawner", "rail", "golden_rail", "detector_rail",
                "activator_rail", "netherite_block", "diamond_block", "emerald_block", "iron_block", "gold_block",
                "lapis_block", "copper_block", "raw_iron_block", "raw_gold_block", "raw_copper_block"}))
        return {Drops::RequiresTool, "pickaxe", pickaxeTier(name)};
    if (containsAny(name, {"andesite", "diorite", "granite", "brick", "purpur", "copper", "iron", "coal", "coral",
                "shulker_box", "glass", "ice"}) || name.starts_with("petrified_oak_") ||
        matches(name, {"beacon", "brewing_stand", "enchanting_table", "conduit", "decorated_pot", "end_portal_frame",
                "respawn_anchor", "heavy_core", "chain", "lightning_rod", "daylight_detector", "daylight_detector_inverted",
                "crafter", "vault", "trial_spawner", "mob_spawner", "sea_lantern", "end_rod"})) return {Drops::Special, "pickaxe"};
    if (matches(name, {"cobweb", "web"})) return {Drops::RequiresTool, "shears"};
    if (name == "bamboo") return {Drops::Hand, "sword"};
    if (matches(name, {"pumpkin_stem", "melon_stem"})) return {Drops::Hand};
    if (woodenConstruction(name) || containsAny(name, {"log", "wood", "stem", "hyphae", "planks", "chest", "barrel",
                "bookshelf", "ladder", "fence", "door"}) ||
        matches(name, {"campfire", "soul_campfire", "scaffolding", "composter", "cartography_table", "fletching_table",
                "loom", "smithing_table", "lectern", "pumpkin", "carved_pumpkin", "melon_block", "honey_block",
                "honeycomb_block", "mangrove_roots", "muddy_mangrove_roots", "standing_sign", "wall_sign", "standing_banner",
                "wall_banner", "crafting_table", "note_block", "jukebox", "beehive", "bee_nest"})) return {Drops::Hand, "axe"};
    if (matches(name, {"snow", "snow_layer", "snow_block"})) return {Drops::RequiresTool, "shovel"};
    if (matches(name, {"powder_snow", "suspicious_sand", "suspicious_gravel"})) return {Drops::Special};
    if (containsAny(name, {"dirt", "sand", "gravel", "clay", "mud"}) ||
        matches(name, {"grass", "grass_block", "grass_path", "farmland", "podzol", "mycelium", "soul_soil"}))
        return {Drops::Hand, "shovel"};
    if (containsAny(name, {"leaves", "moss", "wart_block", "sculk"}) ||
        matches(name, {"hay_block", "dried_kelp_block", "sponge", "wet_sponge"})) return {Drops::Hand, "hoe"};
    if (containsAny(name, {"wool", "carpet"})) return {Drops::Hand, "shears"};
    if (containsAny(name, {"vine", "lichen"})) return {Drops::Special, "shears"};
    if (containsAny(name, {"sapling", "flower"}) || matches(name, {"short_grass", "tall_grass", "tallgrass", "fern",
            "large_fern", "double_plant", "deadbush", "dead_bush", "seagrass", "tall_seagrass", "kelp", "kelp_plant",
            "hanging_roots", "nether_sprouts", "crimson_roots", "warped_roots", "spore_blossom", "lily_pad", "sugar_cane",
            "reeds", "cactus", "cocoa", "wheat", "carrots", "potatoes", "beetroot", "nether_wart", "pitcher_crop",
            "pitcher_plant", "brown_mushroom", "red_mushroom", "allium", "azalea", "azure_bluet", "blue_orchid",
            "big_dripleaf", "small_dripleaf_block", "lilac", "lily_of_the_valley", "mangrove_propagule", "orange_tulip",
            "oxeye_daisy", "peony", "pink_petals", "pink_tulip", "poppy", "red_tulip", "rose_bush", "sea_pickle",
            "sweet_berry_bush", "turtle_egg", "sniffer_egg", "frog_spawn", "waterlily", "white_tulip", "wither_rose"}))
        return {Drops::Hand};
    return {Drops::Special};
}

struct Held {
    std::string id = "minecraft:air";
    uint32_t itemId = 0;
    bool empty = true;
    bool canHarvest = false;
    float speed = 0;
};

inline const char* verdict(Drops drops, const Held& held) {
    if (drops == Drops::Unbreakable) return "unbreakable";
    // Ordinary blocks can drop by hand even when the held Item's specialty predicate is false.
    if (drops == Drops::Hand && held.empty) return "hand_ok";
    if (drops == Drops::Hand || held.canHarvest) return "can_harvest";
    if (drops == Drops::Special) return "drop_rule_unknown";
    if (held.empty) return "tool_required";
    return "cannot_harvest";
}

}
