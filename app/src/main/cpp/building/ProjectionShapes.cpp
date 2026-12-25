#include "ProjectionShapes.h"
#include <algorithm>
#include <cctype>

namespace infinite::building {
namespace {

constexpr std::array<const char*, 16> kColorNames{
    "white", "orange", "magenta", "light_blue", "yellow", "lime", "pink", "gray",
    "light_gray", "cyan", "purple", "blue", "brown", "green", "red", "black"
};
constexpr std::array<const char*, 6> kWoodNames{"oak", "spruce", "birch", "jungle", "acacia", "dark_oak"};
constexpr std::array<const char*, 7> kStoneNames{
    "stone", "granite", "polished_granite", "diorite", "polished_diorite", "andesite", "polished_andesite"
};
constexpr std::array<const char*, 8> kStoneSlabNames{
    "smooth_stone_slab", "sandstone_slab", "oak_slab", "cobblestone_slab",
    "brick_slab", "stone_brick_slab", "quartz_slab", "nether_brick_slab"
};
constexpr std::array<const char*, 8> kStoneSlab2Names{
    "red_sandstone_slab", "purpur_slab", "prismarine_slab", "dark_prismarine_slab",
    "prismarine_brick_slab", "mossy_cobblestone_slab", "smooth_sandstone_slab", "red_nether_brick_slab"
};
constexpr std::array<const char*, 8> kStoneSlab3Names{
    "end_stone_brick_slab", "smooth_red_sandstone_slab", "polished_andesite_slab", "andesite_slab",
    "diorite_slab", "polished_diorite_slab", "granite_slab", "polished_granite_slab"
};
constexpr std::array<const char*, 5> kStoneSlab4Names{
    "mossy_stone_brick_slab", "smooth_quartz_slab", "stone_slab", "cut_sandstone_slab", "cut_red_sandstone_slab"
};
constexpr std::array<const char*, 11> kRedFlowerNames{
    "poppy", "blue_orchid", "allium", "azure_bluet", "red_tulip", "orange_tulip",
    "white_tulip", "pink_tulip", "oxeye_daisy", "cornflower", "lily_of_the_valley"
};
constexpr std::array<const char*, 6> kDoublePlantNames{
    "sunflower", "lilac", "tall_grass", "large_fern", "rose_bush", "peony"
};

std::string stripLeaf(std::string_view raw) {
    const size_t colon = raw.find(':');
    if (colon != std::string_view::npos) raw.remove_prefix(colon + 1);
    const size_t bracket = raw.find('[');
    if (bracket != std::string_view::npos) raw = raw.substr(0, bracket);
    std::string out(raw);
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

bool contains(std::string_view text, std::string_view sub) {
    return text.find(sub) != std::string_view::npos;
}

bool stateFlag(std::string_view states, std::string_view key, std::string_view expected) {
    const size_t pos = states.find(key);
    if (pos == std::string_view::npos) return false;
    const size_t eq = states.find('=', pos + key.size());
    if (eq == std::string_view::npos) return false;
    std::string_view rest = states.substr(eq + 1);
    if (!rest.empty() && rest.front() == '"') rest.remove_prefix(1);
    const size_t end = rest.find_first_of(",]\"}");
    if (end != std::string_view::npos) rest = rest.substr(0, end);
    return rest == expected;
}

bool isTranslucentFullBlock(std::string_view leaf) {
    return (contains(leaf, "glass") && !contains(leaf, "pane")) || leaf == "ice" ||
        leaf == "frosted_ice" || leaf == "slime" || leaf == "honey_block" ||
        leaf == "water" || leaf == "flowing_water" || leaf == "tinted_glass";
}

bool isCutoutFullBlock(std::string_view leaf) {
    return isTranslucentFullBlock(leaf) || contains(leaf, "leaves") ||
        leaf == "mob_spawner" || leaf == "beacon" ||
        leaf == "lava" || leaf == "flowing_lava" ||
        leaf == "scaffolding" || leaf == "mangrove_roots" ||
        leaf == "powder_snow" || leaf == "barrier";
}

bool isCrossPlant(std::string_view leaf) {
    if (contains(leaf, "flower") && leaf != "flower_pot" && !contains(leaf, "flowering_azalea_leaves")) return true;
    if (contains(leaf, "sapling") || contains(leaf, "tulip") ||
        (contains(leaf, "mushroom") && !contains(leaf, "_block") && !contains(leaf, "_stem"))) return true;
    if (contains(leaf, "coral") && !contains(leaf, "_block")) return true;
    if (contains(leaf, "_roots") && leaf != "mangrove_roots") return true;
    if (contains(leaf, "_fungus") || contains(leaf, "amethyst_bud") || leaf == "amethyst_cluster") return true;
    constexpr std::array<std::string_view, 34> kCross{
        "red_flower", "yellow_flower", "dandelion", "poppy", "blue_orchid", "allium", "azure_bluet",
        "oxeye_daisy", "cornflower", "lily_of_the_valley", "wither_rose", "sunflower", "lilac",
        "rose_bush", "peony", "double_plant", "tallgrass", "short_grass", "tall_grass", "fern",
        "large_fern", "deadbush", "dead_bush", "reeds", "sugar_cane", "seagrass", "kelp",
        "web", "cobweb", "fire", "soul_fire", "sweet_berry_bush", "nether_sprouts", "bamboo"
    };
    if (std::ranges::find(kCross, leaf) != kCross.end()) return true;
    return leaf == "azalea" || leaf == "flowering_azalea" || leaf == "mangrove_propagule" ||
        leaf == "hanging_roots" || leaf == "spore_blossom" || leaf == "pointed_dripstone" ||
        leaf == "weeping_vines" || leaf == "twisting_vines" || leaf == "cave_vines" ||
        leaf == "pitcher_plant" || leaf == "big_dripleaf" || leaf == "small_dripleaf" ||
        leaf == "sea_pickle" || leaf == "crimson_roots" || leaf == "warped_roots";
}

bool isHashCrop(std::string_view leaf) {
    return leaf == "wheat" || leaf == "carrots" || leaf == "potatoes" || leaf == "beetroot" ||
        leaf == "beetroots" || leaf == "nether_wart" || leaf == "melon_stem" || leaf == "pumpkin_stem" ||
        leaf == "torchflower_crop" || leaf == "pitcher_crop";
}

bool isFlatFloor(std::string_view leaf) {
    return contains(leaf, "rail") || leaf == "redstone_wire" || leaf == "waterlily" ||
        leaf == "lily_pad" || leaf == "glow_lichen" || leaf == "sculk_vein" ||
        leaf == "frogspawn" || leaf == "pink_petals";
}

BlockShape singleBox(float x0, float y0, float z0, float x1, float y1, float z1,
    bool opaque = false, bool cutout = false, ConnectKind connect = ConnectKind::None,
    bool translucent = false) {
    BlockShape shape;
    shape.boxes[0] = {{x0, y0, z0}, {x1, y1, z1}};
    shape.count = 1;
    shape.kind = ShapeKind::Boxes;
    shape.connect = connect;
    shape.opaqueCube = opaque;
    shape.cutout = cutout;
    shape.translucent = translucent;
    return shape;
}

BlockShape makeSpecial(ShapeKind kind, float height = 1.0f, ConnectKind connect = ConnectKind::None, uint8_t direction = 0) {
    BlockShape shape;
    shape.boxes[0] = {{0.0f, 0.0f, 0.0f}, {1.0f, height, 1.0f}};
    shape.count = 1;
    shape.kind = kind;
    shape.connect = connect;
    shape.direction = direction;
    shape.opaqueCube = false;
    shape.cutout = true;
    return shape;
}

bool isLegacyMultiVariantSlab(std::string_view leaf) {
    return leaf == "wooden_slab" || leaf == "stone_slab" || leaf == "stone_slab2" ||
        leaf == "stone_slab3" || leaf == "stone_slab4" ||
        leaf == "stone_block_slab" || leaf == "stone_block_slab2" ||
        leaf == "stone_block_slab3" || leaf == "stone_block_slab4";
}

uint8_t tripwireHookDirection(uint16_t aux, std::string_view states) {
    if (stateFlag(states, "facing", "south") || stateFlag(states, "direction", "0")) return 0;
    if (stateFlag(states, "facing", "west") || stateFlag(states, "direction", "1")) return 1;
    if (stateFlag(states, "facing", "north") || stateFlag(states, "direction", "2")) return 2;
    if (stateFlag(states, "facing", "east") || stateFlag(states, "direction", "3")) return 3;
    return static_cast<uint8_t>(aux & 0x03U);
}

BlockShape stairShape(uint16_t aux, std::string_view states) {
    const bool upsideDown = (aux & 0x04U) != 0U || stateFlag(states, "half", "top") ||
        stateFlag(states, "upside_down_bit", "true");
    uint8_t dir = static_cast<uint8_t>(aux & 0x03U);
    if (stateFlag(states, "facing", "east") || stateFlag(states, "weirdo_direction", "0")) dir = 0;
    else if (stateFlag(states, "facing", "west") || stateFlag(states, "weirdo_direction", "1")) dir = 1;
    else if (stateFlag(states, "facing", "south") || stateFlag(states, "weirdo_direction", "2")) dir = 2;
    else if (stateFlag(states, "facing", "north") || stateFlag(states, "weirdo_direction", "3")) dir = 3;

    BlockShape shape;
    shape.count = 2;
    shape.opaqueCube = false;
    shape.boxes[0] = upsideDown
        ? ShapeBox{{0.0f, 0.5f, 0.0f}, {1.0f, 1.0f, 1.0f}}
        : ShapeBox{{0.0f, 0.0f, 0.0f}, {1.0f, 0.5f, 1.0f}};
    const float sy0 = upsideDown ? 0.0f : 0.5f;
    const float sy1 = upsideDown ? 0.5f : 1.0f;
    switch (dir) {
    case 0: shape.boxes[1] = {{0.5f, sy0, 0.0f}, {1.0f, sy1, 1.0f}}; break;
    case 1: shape.boxes[1] = {{0.0f, sy0, 0.0f}, {0.5f, sy1, 1.0f}}; break;
    case 2: shape.boxes[1] = {{0.0f, sy0, 0.5f}, {1.0f, sy1, 1.0f}}; break;
    default: shape.boxes[1] = {{0.0f, sy0, 0.0f}, {1.0f, sy1, 0.5f}}; break;
    }
    return shape;
}

BlockShape wallAttachmentShape(uint16_t aux, std::string_view states, float thickness, bool cutout) {
    if (stateFlag(states, "facing", "north") || stateFlag(states, "cardinal_direction", "north") || aux == 2)
        return singleBox(0.0f, 0.0f, 1.0f - thickness, 1.0f, 1.0f, 1.0f, false, cutout);
    if (stateFlag(states, "facing", "south") || stateFlag(states, "cardinal_direction", "south") || aux == 3)
        return singleBox(0.0f, 0.0f, 0.0f, 1.0f, 1.0f, thickness, false, cutout);
    if (stateFlag(states, "facing", "west") || stateFlag(states, "cardinal_direction", "west") || aux == 4)
        return singleBox(1.0f - thickness, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, false, cutout);
    return singleBox(0.0f, 0.0f, 0.0f, thickness, 1.0f, 1.0f, false, cutout);
}

BlockShape trapdoorShape(uint16_t aux, std::string_view states) {
    constexpr float thick = 0.1875f;
    const bool open = (aux & 0x08U) != 0U || stateFlag(states, "open_bit", "true") ||
        stateFlag(states, "open", "true");
    if (open) {
        uint8_t dir = static_cast<uint8_t>(aux & 0x03U);
        if (stateFlag(states, "direction", "0") || stateFlag(states, "facing", "east")) dir = 0;
        else if (stateFlag(states, "direction", "1") || stateFlag(states, "facing", "west")) dir = 1;
        else if (stateFlag(states, "direction", "2") || stateFlag(states, "facing", "south")) dir = 2;
        else if (stateFlag(states, "direction", "3") || stateFlag(states, "facing", "north")) dir = 3;
        switch (dir) {
        case 0: return singleBox(0.0f, 0.0f, 0.0f, thick, 1.0f, 1.0f, false, true);
        case 1: return singleBox(1.0f - thick, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, false, true);
        case 2: return singleBox(0.0f, 0.0f, 0.0f, 1.0f, 1.0f, thick, false, true);
        default: return singleBox(0.0f, 0.0f, 1.0f - thick, 1.0f, 1.0f, 1.0f, false, true);
        }
    }
    const bool top = (aux & 0x04U) != 0U || stateFlag(states, "half", "top") ||
        stateFlag(states, "upside_down_bit", "true");
    return top ? singleBox(0.0f, 1.0f - thick, 0.0f, 1.0f, 1.0f, 1.0f, false, true)
               : singleBox(0.0f, 0.0f, 0.0f, 1.0f, thick, 1.0f, false, true);
}

BlockShape doorShape(uint16_t aux, std::string_view states) {
    constexpr float thick = 0.1875f;
    // Bedrock door direction: 0=east(+X), 1=south(+Z), 2=west(-X), 3=north(-Z)
    uint8_t dir = static_cast<uint8_t>(aux & 0x03U);
    if (stateFlag(states, "direction", "0") || stateFlag(states, "facing", "east")) dir = 0;
    else if (stateFlag(states, "direction", "1") || stateFlag(states, "facing", "south")) dir = 1;
    else if (stateFlag(states, "direction", "2") || stateFlag(states, "facing", "west")) dir = 2;
    else if (stateFlag(states, "direction", "3") || stateFlag(states, "facing", "north")) dir = 3;
    const bool open = ((aux & 0x04U) != 0U && (aux & 0x08U) == 0U) ||
        stateFlag(states, "open_bit", "true") || stateFlag(states, "open", "true");
    if (open) {
        const bool rightHinge = stateFlag(states, "door_hinge_bit", "true") || stateFlag(states, "hinge", "right");
        dir = static_cast<uint8_t>((dir + (rightHinge ? 3U : 1U)) & 0x03U);
    }
    switch (dir) {
    case 0: return singleBox(0.0f, 0.0f, 0.0f, thick, 1.0f, 1.0f, false, true);
    case 1: return singleBox(0.0f, 0.0f, 0.0f, 1.0f, 1.0f, thick, false, true);
    case 2: return singleBox(1.0f - thick, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, false, true);
    default: return singleBox(0.0f, 0.0f, 1.0f - thick, 1.0f, 1.0f, 1.0f, false, true);
    }
}

BlockShape fenceGateShape(uint16_t aux, std::string_view states) {
    uint8_t dir = static_cast<uint8_t>(aux & 0x03U);
    if (stateFlag(states, "direction", "0") || stateFlag(states, "facing", "south")) dir = 0;
    else if (stateFlag(states, "direction", "1") || stateFlag(states, "facing", "west")) dir = 1;
    else if (stateFlag(states, "direction", "2") || stateFlag(states, "facing", "north")) dir = 2;
    else if (stateFlag(states, "direction", "3") || stateFlag(states, "facing", "east")) dir = 3;
    const bool alongZ = (dir == 1U || dir == 3U);
    const bool open = (aux & 0x04U) != 0U || stateFlag(states, "open_bit", "true") || stateFlag(states, "open", "true");
    if (open) {
        BlockShape shape;
        shape.count = 2;
        shape.opaqueCube = false;
        if (alongZ) {
            shape.boxes[0] = {{0.375f, 0.0f, 0.0f}, {0.625f, 1.0f, 0.1875f}};
            shape.boxes[1] = {{0.375f, 0.0f, 0.8125f}, {0.625f, 1.0f, 1.0f}};
        } else {
            shape.boxes[0] = {{0.0f, 0.0f, 0.375f}, {0.1875f, 1.0f, 0.625f}};
            shape.boxes[1] = {{0.8125f, 0.0f, 0.375f}, {1.0f, 1.0f, 0.625f}};
        }
        return shape;
    }
    return alongZ ? singleBox(0.375f, 0.0f, 0.0f, 0.625f, 1.0f, 1.0f)
                  : singleBox(0.0f, 0.0f, 0.375f, 1.0f, 1.0f, 0.625f);
}

} // namespace

BlockShape projectionBlockShape(std::string_view bedrockId, uint16_t aux, std::string_view states) {
    const std::string leaf = stripLeaf(bedrockId);
    if (isCrossPlant(leaf)) {
        const bool shortPlant = leaf == "red_flower" || leaf == "yellow_flower" || leaf == "dandelion" ||
            leaf == "poppy" || leaf == "brown_mushroom" || leaf == "red_mushroom" || contains(leaf, "tulip");
        BlockShape shape = makeSpecial(ShapeKind::Cross, shortPlant ? 0.80f : 1.0f);
        shape.doublePlantUpperLegacy = (leaf == "double_plant" && (aux & 0x08U) != 0U &&
            (aux & 0x07U) == 0U && states.empty());
        return shape;
    }
    if (isHashCrop(leaf)) return makeSpecial(ShapeKind::Hash, 0.90f);
    if (leaf == "tripwire" || leaf == "trip_wire")
        return makeSpecial(ShapeKind::Tripwire, 0.09375f, ConnectKind::Tripwire);
    if (leaf == "tripwire_hook")
        return makeSpecial(ShapeKind::TripwireHook, 0.625f, ConnectKind::None, tripwireHookDirection(aux, states));
    if (isFlatFloor(leaf)) return makeSpecial(ShapeKind::FlatFloor, 0.06f);
    if (contains(leaf, "stairs")) return stairShape(aux, states);
    if (contains(leaf, "slab") && !contains(leaf, "double_")) {
        if (stateFlag(states, "type", "double"))
            return singleBox(0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, true, false);
        const bool modernSingle = !isLegacyMultiVariantSlab(leaf);
        const bool top = (aux & 0x08U) != 0U || (modernSingle && (aux & 0x01U) != 0U) ||
            stateFlag(states, "type", "top") || stateFlag(states, "half", "top") ||
            stateFlag(states, "top_slot_bit", "true") || stateFlag(states, "vertical_half", "top");
        return top ? singleBox(0.0f, 0.5f, 0.0f, 1.0f, 1.0f, 1.0f)
                   : singleBox(0.0f, 0.0f, 0.0f, 1.0f, 0.5f, 1.0f);
    }
    if (leaf == "snow_layer") {
        const uint8_t layers = static_cast<uint8_t>((aux & 0x07U) + 1U);
        if (layers >= 8U) return singleBox(0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, true, false);
        return singleBox(0.0f, 0.0f, 0.0f, 1.0f, static_cast<float>(layers) * 0.125f, 1.0f);
    }
    if (contains(leaf, "carpet") || contains(leaf, "pressure_plate"))
        return singleBox(0.0f, 0.0f, 0.0f, 1.0f, 0.0625f, 1.0f);
    if (contains(leaf, "trapdoor")) return trapdoorShape(aux, states);
    if (contains(leaf, "_door") || leaf == "wooden_door" || leaf == "iron_door")
        return doorShape(aux, states);
    if (leaf == "ladder" || leaf == "vine" || contains(leaf, "wall_sign") || contains(leaf, "wall_banner"))
        return wallAttachmentShape(aux, states, 0.125f, true);
    if (contains(leaf, "fence_gate")) return fenceGateShape(aux, states);
    if (contains(leaf, "fence")) return singleBox(0.375f, 0.0f, 0.375f, 0.625f, 1.0f, 0.625f, false, false, ConnectKind::Fence);
    if (contains(leaf, "_wall") || leaf == "cobblestone_wall")
        return singleBox(0.25f, 0.0f, 0.25f, 0.75f, 1.0f, 0.75f, false, false, ConnectKind::Wall);
    if (contains(leaf, "glass_pane") || leaf == "iron_bars")
        return singleBox(0.4375f, 0.0f, 0.4375f, 0.5625f, 1.0f, 0.5625f, false, true, ConnectKind::Pane);
    if (leaf == "chain" || leaf == "lightning_rod" || leaf == "end_rod")
        return singleBox(0.4375f, 0.0f, 0.4375f, 0.5625f, 1.0f, 0.5625f, false, true);
    if (leaf == "chest" || leaf == "trapped_chest" || leaf == "ender_chest")
        return singleBox(0.0625f, 0.0f, 0.0625f, 0.9375f, 0.875f, 0.9375f);
    if (leaf == "bed") return singleBox(0.0f, 0.0f, 0.0f, 1.0f, 0.5625f, 1.0f);
    if (leaf == "enchanting_table") return singleBox(0.0f, 0.0f, 0.0f, 1.0f, 0.75f, 1.0f);
    if (contains(leaf, "daylight_detector") || leaf == "campfire" || leaf == "soul_campfire")
        return singleBox(0.0f, 0.0f, 0.0f, 1.0f, 0.375f, 1.0f, false, true);
    if (contains(leaf, "repeater") || contains(leaf, "comparator"))
        return singleBox(0.0f, 0.0f, 0.0f, 1.0f, 0.125f, 1.0f, false, true);
    if (contains(leaf, "torch")) return singleBox(0.4375f, 0.0f, 0.4375f, 0.5625f, 0.625f, 0.5625f, false, true);
    if (contains(leaf, "lantern")) return singleBox(0.3125f, 0.0f, 0.3125f, 0.6875f, 0.4375f, 0.6875f, false, true);
    if (contains(leaf, "button") || leaf == "lever") return singleBox(0.3125f, 0.0f, 0.375f, 0.6875f, 0.125f, 0.625f);
    if (leaf == "flower_pot" || contains(leaf, "skull") || contains(leaf, "_head"))
        return singleBox(0.25f, 0.0f, 0.25f, 0.75f, 0.5f, 0.75f);
    const bool translucent = isTranslucentFullBlock(leaf);
    const bool cutout = isCutoutFullBlock(leaf);
    return singleBox(0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, !cutout, cutout, ConnectKind::None, translucent);
}

bool isProjectionAir(std::string_view rawId) {
    const std::string leaf = stripLeaf(rawId);
    return leaf.empty() || leaf == "air" || leaf == "cave_air" || leaf == "void_air" ||
        leaf == "structure_void" || leaf == "light_block";
}

CanonicalBlock canonicalizeProjectionBlock(std::string_view rawId, uint16_t aux) {
    std::string leaf = stripLeaf(rawId);
    const uint16_t color = aux & 0x0FU;
    if (leaf == "wool") return {std::string(kColorNames[color]) + "_wool", 0, false};
    if (leaf == "concrete") return {std::string(kColorNames[color]) + "_concrete", 0, false};
    if (leaf == "concrete_powder" || leaf == "concretepowder")
        return {std::string(kColorNames[color]) + "_concrete_powder", 0, false};
    if (leaf == "stained_hardened_clay") return {std::string(kColorNames[color]) + "_terracotta", 0, false};
    if (leaf == "stained_glass") return {std::string(kColorNames[color]) + "_stained_glass", 0, false};
    if (leaf == "stained_glass_pane") return {std::string(kColorNames[color]) + "_stained_glass_pane", 0, false};
    if (leaf == "carpet") return {std::string(kColorNames[color]) + "_carpet", 0, false};
    if (leaf == "shulker_box") return {std::string(kColorNames[color]) + "_shulker_box", 0, false};
    if (leaf == "planks" && aux < kWoodNames.size()) return {std::string(kWoodNames[aux]) + "_planks", 0, false};
    if (leaf == "wooden_slab" && (aux & 0x07U) < kWoodNames.size()) return {std::string(kWoodNames[aux & 0x07U]) + "_slab", 0, false};
    if (leaf == "double_wooden_slab" && (aux & 0x07U) < kWoodNames.size())
        return {std::string("double_") + kWoodNames[aux & 0x07U] + "_slab", 0, false};
    if (leaf == "stone_slab") return {kStoneSlabNames[aux & 0x07U], 0, false};
    if (leaf == "double_stone_slab") return {std::string("double_") + kStoneSlabNames[aux & 0x07U], 0, false};
    if (leaf == "stone_slab2" || leaf == "stone_block_slab2") return {kStoneSlab2Names[aux & 0x07U], 0, false};
    if (leaf == "double_stone_slab2" || leaf == "double_stone_block_slab2")
        return {std::string("double_") + kStoneSlab2Names[aux & 0x07U], 0, false};
    if (leaf == "stone_slab3" || leaf == "stone_block_slab3") return {kStoneSlab3Names[aux & 0x07U], 0, false};
    if (leaf == "double_stone_slab3" || leaf == "double_stone_block_slab3")
        return {std::string("double_") + kStoneSlab3Names[aux & 0x07U], 0, false};
    if (leaf == "stone_slab4" || leaf == "stone_block_slab4") {
        const size_t idx = std::min<size_t>(aux & 0x07U, kStoneSlab4Names.size() - 1U);
        return {kStoneSlab4Names[idx], 0, false};
    }
    if (leaf == "double_stone_slab4" || leaf == "double_stone_block_slab4") {
        const size_t idx = std::min<size_t>(aux & 0x07U, kStoneSlab4Names.size() - 1U);
        return {std::string("double_") + kStoneSlab4Names[idx], 0, false};
    }
    if (leaf == "fence" && aux < kWoodNames.size()) return {std::string(kWoodNames[aux]) + "_fence", 0, false};
    if (leaf == "leaves") return {std::string(kWoodNames[aux & 0x03U]) + "_leaves", 0, false};
    if (leaf == "leaves2") return {std::string(kWoodNames[4 + (aux & 0x01U)]) + "_leaves", 0, false};
    if (leaf == "log") return {std::string(kWoodNames[aux & 0x03U]) + "_log", 0, false};
    if (leaf == "log2") return {std::string(kWoodNames[4 + (aux & 0x01U)]) + "_log", 0, false};
    if (leaf == "sapling" && (aux & 0x07U) < kWoodNames.size()) return {std::string(kWoodNames[aux & 0x07U]) + "_sapling", 0, false};
    if (leaf == "red_flower" && aux < kRedFlowerNames.size()) return {kRedFlowerNames[aux], 0, false};
    if (leaf == "yellow_flower") return {"dandelion", 0, false};
    if (leaf == "tallgrass") return {(aux & 0x03U) == 2U ? "fern" : "short_grass", 0, false};
    if (leaf == "double_plant" && (aux & 0x07U) < kDoublePlantNames.size()) return {kDoublePlantNames[aux & 0x07U], 0, false};
    if (leaf == "hardened_clay") return {"terracotta", 0, false};
    if (leaf == "stone" && aux < kStoneNames.size()) return {kStoneNames[aux], 0, false};
    if (leaf == "grass_block") leaf = "grass";
    else if (leaf == "silver_glazed_terracotta") leaf = "light_gray_glazed_terracotta";
    else if (leaf == "lit_redstone_ore") leaf = "redstone_ore";
    else if (leaf == "lit_furnace") leaf = "furnace";
    else if (leaf == "lit_blast_furnace") leaf = "blast_furnace";
    else if (leaf == "lit_smoker") leaf = "smoker";
    else if (leaf == "unlit_redstone_torch") leaf = "redstone_torch";
    else if (leaf == "lit_redstone_lamp") leaf = "redstone_lamp";
    else if (leaf == "powered_repeater" || leaf == "unpowered_repeater") leaf = "repeater";
    else if (leaf == "powered_comparator" || leaf == "unpowered_comparator") leaf = "comparator";
    else if (leaf == "flowing_water") leaf = "water";
    else if (leaf == "flowing_lava") leaf = "lava";
    else if (leaf == "standing_sign" || leaf == "wall_sign") leaf = "oak_sign";
    else if (leaf == "normal_stone_stairs") leaf = "stone_stairs";
    else if (leaf == "brick_block") leaf = "bricks";
    else if (leaf == "nether_brick") leaf = "nether_bricks";
    else if (leaf == "waterlily") leaf = "lily_pad";
    else if (leaf == "reeds") leaf = "sugar_cane";
    else if (leaf == "web") leaf = "cobweb";
    else if (leaf == "wooden_door") leaf = "oak_door";
    else if (leaf == "quartz_block" && (aux & 0x03U) == 1U) return {"chiseled_quartz_block", 0, false};
    else if (leaf == "quartz_block" && (aux & 0x03U) == 2U) return {"quartz_pillar", 0, false};
    else if (leaf == "quartz_block" && (aux & 0x03U) == 3U) return {"smooth_quartz", 0, false};
    else if (leaf == "stonebrick") {
        constexpr std::array<const char*, 4> bricks{"stone_bricks", "mossy_stone_bricks", "cracked_stone_bricks", "chiseled_stone_bricks"};
        return {bricks[aux & 0x03U], 0, false};
    }
    return {std::move(leaf), aux, false};
}

MaterialRequirement projectionMaterialKey(std::string_view rawId, uint16_t aux) {
    CanonicalBlock canonical = canonicalizeProjectionBlock(rawId, aux);
    std::string key = std::move(canonical.name);
    uint32_t multiplier = 1;
    if (key.starts_with("double_") && key.ends_with("_slab")) {
        key.erase(0, 7);
        multiplier = 2;
    } else {
        const size_t pos = key.find("_double_slab");
        if (pos != std::string::npos) {
            key.replace(pos, 12, "_slab");
            multiplier = 2;
        }
    }
    if (key == "redstone_wire") key = "redstone";
    else if (key == "wall_torch") key = "torch";
    else if (key == "soul_wall_torch") key = "soul_torch";
    else if (key == "redstone_wall_torch") key = "redstone_torch";
    else if (key == "standing_banner" || key == "wall_banner") key = "banner";
    else if (key == "tripwire") key = "string";
    else if (key == "wheat") key = "wheat_seeds";
    else if (key == "carrots") key = "carrot";
    else if (key == "potatoes") key = "potato";
    else if (key == "beetroot" || key == "beetroots") key = "beetroot_seeds";
    else if (key == "frame") key = "item_frame";
    else if (key == "glow_frame") key = "glow_item_frame";
    else if (key.ends_with("_standing_sign")) key.replace(key.size() - 14, 14, "_sign");
    else if (key.ends_with("_wall_sign")) key.replace(key.size() - 10, 10, "_sign");
    return {std::move(key), multiplier};
}

std::array<float, 4> projectionFallbackTint(std::string_view bedrockId, uint16_t aux) {
    uint32_t hash = 2166136261U;
    for (unsigned char ch : bedrockId) hash = (hash ^ ch) * 16777619U;
    hash = (hash ^ aux) * 16777619U;
    const float r = (96.0f + static_cast<float>(hash & 127U)) / 255.0f;
    const float g = (96.0f + static_cast<float>((hash >> 8) & 127U)) / 255.0f;
    const float b = (96.0f + static_cast<float>((hash >> 16) & 127U)) / 255.0f;
    return {r, g, b, 1.0f};
}

}
