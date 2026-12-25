package com.vdl.kong520.ui

import org.json.JSONArray
import org.json.JSONObject
import java.util.Locale

/** Maps Bedrock/Java block identifiers, aux values, and block states onto 6-face vanilla texture paths and tints. */
internal object ProjectionTextureRules {
    private const val TINT_GRASS = 0x7CBD6B
    private const val TINT_WATER = 0x3F76E4
    private const val TINT_REDSTONE = 0xB80000
    private val FACE_NAMES = arrayOf("north", "south", "west", "east", "down", "up")
    private val WOOD_NAMES = arrayOf("oak", "spruce", "birch", "jungle", "acacia", "dark_oak")
    private val COLOR_NAMES = arrayOf(
        "white", "orange", "magenta", "light_blue", "yellow", "lime", "pink", "gray",
        "light_gray", "cyan", "purple", "blue", "brown", "green", "red", "black"
    )
    private val CLASSIC_DOORS = arrayOf(
        "wooden_door", "spruce_door", "birch_door", "jungle_door", "acacia_door", "dark_oak_door", "iron_door"
    )
    private val DOUBLE_PLANT_NAMES = arrayOf(
        "sunflower", "lilac", "tall_grass", "large_fern", "rose_bush", "peony"
    )
    private val RED_FLOWER_NAMES = arrayOf(
        "poppy", "blue_orchid", "allium", "azure_bluet", "red_tulip", "orange_tulip",
        "white_tulip", "pink_tulip", "oxeye_daisy", "cornflower", "lily_of_the_valley"
    )
    private val WALL_VARIANTS = arrayOf(
        "cobblestone", "mossy_cobblestone", "granite", "diorite", "andesite", "sandstone",
        "brick_block", "stonebrick", "mossy_stone_brick", "nether_brick", "end_bricks",
        "prismarine", "red_sandstone", "red_nether_brick"
    )
    private val CARRIED_FIRST_BLOCKS = setOf(
        "grass", "grass_block", "leaves", "leaves2", "oak_leaves", "spruce_leaves", "birch_leaves",
        "jungle_leaves", "acacia_leaves", "dark_oak_leaves", "mangrove_leaves", "azalea_leaves",
        "flowering_azalea_leaves", "vine", "waterlily", "lily_pad"
    )
    private val LEGACY_AXIS_PILLARS = setOf("log", "log2", "hay_block", "bone_block")
    private val MODERN_AXIS_PILLARS = setOf(
        "basalt", "polished_basalt", "deepslate", "bamboo_block", "stripped_bamboo_block",
        "crimson_stem", "warped_stem", "stripped_crimson_stem", "stripped_warped_stem",
        "ochre_froglight", "pearlescent_froglight", "verdant_froglight"
    )
    private val HORIZONTAL_FACING_BLOCKS = setOf(
        "furnace", "lit_furnace", "blast_furnace", "lit_blast_furnace", "smoker", "lit_smoker",
        "chest", "trapped_chest", "ender_chest", "barrel", "observer", "dispenser", "dropper",
        "piston", "sticky_piston", "carved_pumpkin", "pumpkin", "lit_pumpkin", "jack_o_lantern",
        "loom", "beehive", "bee_nest", "command_block", "chain_command_block",
        "repeating_command_block", "stonecutter_block", "lectern", "crafter"
    )

    fun resolveSixFacePaths(
        blocks: JSONObject,
        terrain: JSONObject,
        rawName: String,
        aux: Int,
        states: String,
        tileExists: (String) -> Boolean
    ): Array<String?> {
        val leaf = rawName.lowercase(Locale.ROOT).removePrefix("minecraft:").substringBefore('[')
        val direct = resolveSpecialBlock(blocks, terrain, leaf, aux, states, tileExists)
        if (direct != null) return direct

        val candidates = candidateLookupKeys(leaf, aux)
        for ((key, variantAux) in candidates) {
            val blockEntry = blocks.optJSONObject(key) ?: blocks.optJSONObject("minecraft:$key")
            if (blockEntry != null) {
                val resolved = resolveFromBlockEntry(terrain, key, blockEntry, variantAux)
                if (resolved.any { it != null && tileExists(it) }) {
                    return applyHorizontalFacing(leaf, aux, states, applyPillarAxis(leaf, aux, states, resolved))
                }
            }
            val single = resolveTerrainPath(terrain, key, variantAux)
            if (single != null && tileExists(single)) return Array(6) { single }
        }
        val fallback = "textures/blocks/$leaf"
        return Array(6) { fallback }
    }

    fun tintForBlock(rawName: String, path: String?): Int {
        if (path == null || path.contains("carried")) return 0
        val lower = rawName.lowercase(Locale.ROOT)
        val p = path.lowercase(Locale.ROOT)
        if (p.contains("redstone_dust")) return TINT_REDSTONE
        if (p.contains("water")) return TINT_WATER
        if (p.contains("grass_top") || p.contains("leaves") || p.contains("vine") ||
            p.contains("waterlily") || p.contains("tallgrass") || p.contains("fern") ||
            p.contains("double_plant_grass") || p.contains("double_plant_fern") ||
            p.contains("reeds") || p.contains("sugar_cane") ||
            (lower.contains("leaves") && !lower.contains("cherry") && !lower.contains("azalea"))) {
            return TINT_GRASS
        }
        return 0
    }

    private fun resolveSpecialBlock(
        blocks: JSONObject,
        terrain: JSONObject,
        leaf: String,
        aux: Int,
        states: String,
        tileExists: (String) -> Boolean
    ): Array<String?>? {
        resolveSlab(terrain, leaf, aux)?.let { return it }
        resolveLogOrWood(terrain, leaf, aux, states)?.let { return it }
        resolveDoublePlant(terrain, leaf, aux, states)?.let { return it }
        resolveGlassPane(terrain, leaf, aux)?.let { return it }
        resolveClassicDoor(terrain, leaf, aux, states)?.let { return it }

        resolveBedrockCompat(leaf, aux)?.let { return it }
        if (leaf == "tripwire" || leaf == "trip_wire") {
            val path = resolveTerrainPath(terrain, "trip_wire", 0) ?: "textures/blocks/trip_wire"
            return Array(6) { path }
        }
        if (leaf == "tripwire_hook") {
            val hook = resolveTerrainPath(terrain, "trip_wire_source", 0) ?: "textures/blocks/trip_wire_source"
            val base = resolveTerrainPath(terrain, "trip_wire_base", 0) ?: "textures/blocks/planks_oak"
            return arrayOf(hook, hook, hook, hook, base, base)
        }
        if (leaf == "tallgrass") {
            val idx = aux and 3
            val path = resolveTerrainPath(terrain, "tallgrass", idx)
                ?: if (idx == 2) "textures/blocks/fern" else "textures/blocks/tallgrass"
            return Array(6) { path }
        }
        if (leaf == "short_grass") return Array(6) { "textures/blocks/tallgrass" }
        if (leaf == "fern") return Array(6) { "textures/blocks/fern" }
        if (leaf == "carpet") {
            val path = resolveTerrainPath(terrain, "wool", aux and 15) ?: return null
            return Array(6) { path }
        }
        if (leaf == "concrete_powder" || leaf == "concretepowder") {
            val path = resolveTerrainPath(terrain, "concretePowder", aux and 15) ?: return null
            return Array(6) { path }
        }
        if (leaf == "stained_hardened_clay") {
            val key = "${COLOR_NAMES[aux and 15]}_terracotta"
            val entry = blocks.optJSONObject(key) ?: return null
            return resolveFromBlockEntry(terrain, key, entry, 0)
        }
        if (leaf == "leaves") {
            val path = resolveTerrainPath(terrain, "leaves", aux and 3) ?: return null
            return Array(6) { path }
        }
        if (leaf == "leaves2") {
            val path = resolveTerrainPath(terrain, "leaves2", aux and 1) ?: return null
            return Array(6) { path }
        }
        if (leaf == "fence") {
            val path = resolveTerrainPath(terrain, "planks", (aux and 7).coerceIn(0, WOOD_NAMES.lastIndex)) ?: return null
            return Array(6) { path }
        }
        if (leaf == "sapling") {
            val path = resolveTerrainPath(terrain, "sapling", (aux and 7).coerceIn(0, 5)) ?: return null
            return Array(6) { path }
        }
        if (leaf == "quartz_block") return resolveQuartzBlock(terrain, aux, states)
        if (leaf == "sandstone" || leaf == "red_sandstone") return resolveSandstone(terrain, leaf, aux)
        if (leaf == "prismarine") {
            val path = resolveTerrainPath(terrain, "prismarine", (aux and 3).coerceIn(0, 2)) ?: return null
            return Array(6) { path }
        }
        if (leaf == "stone") {
            val path = resolveTerrainPath(terrain, "stone", (aux and 7).coerceIn(0, 6)) ?: return null
            return Array(6) { path }
        }
        if (leaf == "dirt" && aux > 0) {
            val key = if (aux == 1) "coarse_dirt" else "podzol"
            val entry = blocks.optJSONObject(key) ?: return null
            return resolveFromBlockEntry(terrain, key, entry, 0)
        }
        if (leaf == "sand" && aux == 1) {
            val entry = blocks.optJSONObject("red_sand") ?: return null
            return resolveFromBlockEntry(terrain, "red_sand", entry, 0)
        }
        if (leaf == "cobblestone_wall" && aux > 0) {
            val variant = WALL_VARIANTS[(aux and 15).coerceIn(0, WALL_VARIANTS.lastIndex)]
            val entry = blocks.optJSONObject(variant)
            if (entry != null) {
                val resolved = resolveFromBlockEntry(terrain, variant, entry, 0)
                if (resolved.any { it != null && tileExists(it) }) return resolved
            }
            val single = resolveTerrainPath(terrain, variant, 0)
            if (single != null && tileExists(single)) return Array(6) { single }
        }
        return null
    }

    private fun resolveSlab(terrain: JSONObject, leaf: String, aux: Int): Array<String?>? {
        if (leaf == "wooden_slab" || leaf == "double_wooden_slab") {
            val path = resolveTerrainPath(terrain, "planks", (aux and 7).coerceIn(0, WOOD_NAMES.lastIndex)) ?: return null
            return Array(6) { path }
        }
        val (topKey, sideKey, maxVariant) = when (leaf) {
            "stone_slab", "double_stone_slab", "stone_block_slab", "double_stone_block_slab" ->
                Triple("stone_slab_top", "stone_slab_side", 7)
            "stone_slab2", "double_stone_slab2", "stone_block_slab2", "double_stone_block_slab2" ->
                Triple("stone_slab_top_2", "stone_slab_side_2", 7)
            "stone_slab3", "double_stone_slab3", "stone_block_slab3", "double_stone_block_slab3" ->
                Triple("stone_slab_top_3", "stone_slab_side_3", 7)
            "stone_slab4", "double_stone_slab4", "stone_block_slab4", "double_stone_block_slab4" ->
                Triple("stone_slab_top_4", "stone_slab_side_4", 4)
            else -> return null
        }
        val variant = (aux and 7).coerceIn(0, maxVariant)
        val top = resolveTerrainPath(terrain, topKey, variant)
        val side = resolveTerrainPath(terrain, sideKey, variant) ?: top
        if (top == null && side == null) return null
        return arrayOf(side, side, side, side, top ?: side, top ?: side)
    }

    private fun resolveLogOrWood(terrain: JSONObject, leaf: String, aux: Int, states: String): Array<String?>? {
        if (leaf == "log" || leaf == "log2") {
            val species = if (leaf == "log") (aux and 3) else (aux and 1)
            val topKey = if (leaf == "log") "log_top" else "log_top2"
            val sideKey = if (leaf == "log") "log_side" else "log_side2"
            val top = resolveTerrainPath(terrain, topKey, species)
            val side = resolveTerrainPath(terrain, sideKey, species) ?: top
            if (top == null && side == null) return null
            val base = arrayOf(side, side, side, side, top ?: side, top ?: side)
            return applyPillarAxis(leaf, aux, states, base)
        }
        if (leaf == "wood") {
            val species = (aux and 7).coerceIn(0, WOOD_NAMES.lastIndex)
            val stripped = if ((aux and 8) != 0) 1 else 0
            val bark = resolveTerrainPath(terrain, "wood", species * 2 + stripped) ?: return null
            return Array(6) { bark }
        }
        return null
    }

    private fun resolveDoublePlant(terrain: JSONObject, leaf: String, aux: Int, states: String): Array<String?>? {
        val plantIdx = when {
            leaf == "double_plant" -> (aux and 7).coerceIn(0, DOUBLE_PLANT_NAMES.lastIndex)
            else -> DOUBLE_PLANT_NAMES.indexOf(leaf)
        }
        if (plantIdx < 0) return null
        val upper = (aux and 8) != 0 || stateHas(states, "half", "upper") ||
            stateHas(states, "upper_block_bit", "true")
        val bottom = resolveTerrainPath(terrain, "double_plant_bottom", plantIdx)
        val top = resolveTerrainPath(terrain, "double_plant_top", plantIdx) ?: bottom
        if (bottom == null && top == null) return null
        val main = if (upper) top else bottom
        val topSlot = top ?: main
        val front = if (plantIdx == 0) "textures/blocks/double_plant_sunflower_front" else topSlot
        // Slot 0: active half; Slot 1: upper half; Slot 2: upper blossom overlay (for legacy double_plant:8 peeking below);
        // Slot 5: active blossom overlay (differs from slot 0 only for sunflower upper half).
        val activeOverlay = if (upper) front else main
        return arrayOf(main, topSlot, front, main, main, activeOverlay)
    }

    private fun resolveGlassPane(terrain: JSONObject, leaf: String, aux: Int): Array<String?>? {
        if (leaf == "glass_pane") {
            val side = resolveTerrainPath(terrain, "glass", 0) ?: "textures/blocks/glass"
            val rim = resolveTerrainPath(terrain, "glass_pane_top", 0) ?: side
            return arrayOf(side, side, side, side, rim, rim)
        }
        if (leaf == "stained_glass_pane") {
            val c = aux and 15
            val side = resolveTerrainPath(terrain, "stained_glass", c) ?: return null
            val rim = resolveTerrainPath(terrain, "stained_glass_pane_top", c) ?: side
            return arrayOf(side, side, side, side, rim, rim)
        }
        if (leaf.endsWith("_stained_glass_pane")) {
            val color = leaf.removeSuffix("_stained_glass_pane")
            val idx = COLOR_NAMES.indexOf(color)
            if (idx >= 0) {
                val side = resolveTerrainPath(terrain, "stained_glass", idx) ?: return null
                val rim = resolveTerrainPath(terrain, "stained_glass_pane_top", idx) ?: side
                return arrayOf(side, side, side, side, rim, rim)
            }
        }
        if (leaf == "iron_bars") {
            val bars = resolveTerrainPath(terrain, "iron_bars", 0) ?: "textures/blocks/iron_bars"
            return Array(6) { bars }
        }
        return null
    }

    private fun resolveClassicDoor(terrain: JSONObject, leaf: String, aux: Int, states: String): Array<String?>? {
        val lookup = if (leaf == "oak_door") "wooden_door" else leaf
        val idx = CLASSIC_DOORS.indexOf(lookup)
        if (idx < 0) return null
        val upper = (aux and 8) != 0 || stateHas(states, "half", "upper") ||
            stateHas(states, "upper_block_bit", "true")
        val key = if (upper) "door_upper" else "door_lower"
        val path = resolveTerrainPath(terrain, key, idx) ?: return null
        return Array(6) { path }
    }

    private fun resolveQuartzBlock(terrain: JSONObject, aux: Int, states: String): Array<String?>? {
        val variant = aux and 3
        val top = resolveTerrainPath(terrain, "quartz_block_top", variant)
        val bottom = resolveTerrainPath(terrain, "quartz_block_bottom", variant) ?: top
        val side = resolveTerrainPath(terrain, "quartz_block_side", variant) ?: top
        if (top == null && side == null) return null
        val base = arrayOf(side, side, side, side, bottom ?: side, top ?: side)
        if (variant != 2) return base
        return rotatePillarFaces(pillarAxis(true, aux, states), base)
    }

    private fun resolveSandstone(terrain: JSONObject, leaf: String, aux: Int): Array<String?>? {
        val variant = aux and 3
        val prefix = if (leaf == "red_sandstone") "redsandstone" else "sandstone"
        val top = resolveTerrainPath(terrain, "${prefix}_top", variant)
        val bottom = resolveTerrainPath(terrain, "${prefix}_bottom", variant) ?: top
        val side = resolveTerrainPath(terrain, "${prefix}_side", variant) ?: top
        if (top == null && side == null) return null
        return arrayOf(side, side, side, side, bottom ?: side, top ?: side)
    }

    private fun applyPillarAxis(leaf: String, aux: Int, states: String, faces: Array<String?>): Array<String?> {
        val legacy = leaf in LEGACY_AXIS_PILLARS
        val modern = leaf in MODERN_AXIS_PILLARS || leaf.endsWith("_log") || leaf.endsWith("_stem")
        if (!legacy && !modern) return faces
        return rotatePillarFaces(pillarAxis(legacy, aux, states), faces)
    }

    private fun pillarAxis(legacyEncoding: Boolean, aux: Int, states: String): Int {
        if (legacyEncoding && ((aux shr 2) and 3) == 3) return 3
        if (stateHas(states, "pillar_axis", "x") || stateHas(states, "axis", "x")) return 1
        if (stateHas(states, "pillar_axis", "z") || stateHas(states, "axis", "z")) return 2
        if (stateHas(states, "pillar_axis", "y") || stateHas(states, "axis", "y")) return 0
        return if (legacyEncoding) (aux shr 2) and 3 else (aux and 3)
    }

    private fun rotatePillarFaces(axis: Int, faces: Array<String?>): Array<String?> {
        val side = faces[0] ?: faces[2] ?: faces[5]
        val endUp = faces[5] ?: side
        val endDown = faces[4] ?: endUp
        return when (axis) {
            1 -> arrayOf(side, side, endDown, endUp, side, side) // X axis
            2 -> arrayOf(endDown, endUp, side, side, side, side) // Z axis
            3 -> arrayOf(side, side, side, side, side, side)     // all-bark wood
            else -> faces                                        // Y axis
        }
    }

    private fun applyHorizontalFacing(leaf: String, aux: Int, states: String, faces: Array<String?>): Array<String?> {
        if (leaf !in HORIZONTAL_FACING_BLOCKS) return faces
        val facing = when {
            stateHas(states, "facing", "north") || stateHas(states, "cardinal_direction", "north") ||
                stateHas(states, "facing_direction", "2") -> 0
            stateHas(states, "facing", "south") || stateHas(states, "cardinal_direction", "south") ||
                stateHas(states, "facing_direction", "3") -> 1
            stateHas(states, "facing", "west") || stateHas(states, "cardinal_direction", "west") ||
                stateHas(states, "facing_direction", "4") -> 2
            stateHas(states, "facing", "east") || stateHas(states, "cardinal_direction", "east") ||
                stateHas(states, "facing_direction", "5") -> 3
            else -> when (aux and 7) {
                2 -> 0; 3 -> 1; 4 -> 2; 5 -> 3
                else -> return faces
            }
        }
        val front = faces[1] ?: faces[0]
        val back = faces[0] ?: faces[1]
        val left = faces[2] ?: faces[3] ?: back
        val right = faces[3] ?: faces[2] ?: back
        return when (facing) {
            0 -> arrayOf(front, back, right, left, faces[4], faces[5])
            1 -> arrayOf(back, front, left, right, faces[4], faces[5])
            2 -> arrayOf(left, right, front, back, faces[4], faces[5])
            else -> arrayOf(right, left, back, front, faces[4], faces[5])
        }
    }

    private fun resolveBedrockCompat(leaf: String, aux: Int): Array<String?>? {
        fun all(path: String): Array<String?> = Array(6) { path }
        fun topSide(top: String, side: String, bottom: String = side): Array<String?> =
            arrayOf(side, side, side, side, bottom, top)
        return when (leaf) {
            "water", "flowing_water" -> all("textures/blocks/water_still")
            "lava", "flowing_lava" -> all("textures/blocks/lava_still")
            "fire" -> all("textures/blocks/fire_0")
            "soul_fire" -> all("textures/blocks/soul_fire_0")
            "redstone_wire" -> all("textures/blocks/redstone_dust_cross")
            "unpowered_repeater", "repeater" -> all("textures/blocks/repeater_off")
            "powered_repeater" -> all("textures/blocks/repeater_on")
            "unpowered_comparator", "comparator" -> all("textures/blocks/comparator_off")
            "powered_comparator" -> all("textures/blocks/comparator_on")
            "torch", "wall_torch" -> all("textures/blocks/torch_on")
            "soul_torch", "soul_wall_torch" -> all("textures/blocks/soul_torch")
            "redstone_torch", "redstone_wall_torch" -> all("textures/blocks/redstone_torch_on")
            "unlit_redstone_torch" -> all("textures/blocks/redstone_torch_off")
            "lantern" -> all("textures/blocks/lantern")
            "soul_lantern" -> all("textures/blocks/soul_lantern")
            "chain" -> all("textures/blocks/chain1")
            "anvil" -> topSide("textures/blocks/anvil_top_damaged_0", "textures/blocks/anvil_base")
            "cake" -> topSide("textures/blocks/cake_top", "textures/blocks/cake_side", "textures/blocks/cake_bottom")
            "cauldron", "lava_cauldron" -> topSide("textures/blocks/cauldron_top", "textures/blocks/cauldron_side", "textures/blocks/cauldron_bottom")
            "enchanting_table" -> topSide("textures/blocks/enchanting_table_top", "textures/blocks/enchanting_table_side", "textures/blocks/enchanting_table_bottom")
            "hopper" -> topSide("textures/blocks/hopper_top", "textures/blocks/hopper_outside")
            "barrel" -> topSide("textures/blocks/barrel_top", "textures/blocks/barrel_side", "textures/blocks/barrel_bottom")
            "scaffolding" -> topSide("textures/blocks/scaffolding_top", "textures/blocks/scaffolding_side", "textures/blocks/scaffolding_bottom")
            "farmland" -> topSide(if (aux > 0) "textures/blocks/farmland_wet" else "textures/blocks/farmland_dry", "textures/blocks/dirt")
            "grass_path", "dirt_path" -> topSide("textures/blocks/grass_path_top", "textures/blocks/grass_path_side", "textures/blocks/dirt")
            "bed" -> topSide("textures/blocks/bed_head_top", "textures/blocks/bed_head_side", "textures/blocks/planks_oak")
            "rail" -> all("textures/blocks/rail_normal")
            "golden_rail" -> all(if ((aux and 8) != 0) "textures/blocks/rail_golden_powered" else "textures/blocks/rail_golden")
            "detector_rail" -> all("textures/blocks/rail_detector")
            "activator_rail" -> all("textures/blocks/rail_activator")
            "brown_mushroom_block" -> all("textures/blocks/mushroom_block_skin_brown")
            "red_mushroom_block" -> all("textures/blocks/mushroom_block_skin_red")
            "wheat" -> all("textures/blocks/wheat_stage_${(aux and 7).coerceIn(0, 7)}")
            "carrots" -> all("textures/blocks/carrots_stage_${((aux and 7) / 2).coerceIn(0, 3)}")
            "potatoes" -> all("textures/blocks/potatoes_stage_${((aux and 7) / 2).coerceIn(0, 3)}")
            "beetroot", "beetroots" -> all("textures/blocks/beetroots_stage_${(aux and 3).coerceIn(0, 3)}")
            "nether_wart" -> all("textures/blocks/nether_wart_stage_${(aux and 3).coerceIn(0, 2)}")
            else -> if (leaf.endsWith("_bed")) topSide("textures/blocks/bed_head_top", "textures/blocks/bed_head_side", "textures/blocks/planks_oak") else null
        }
    }

    private fun candidateLookupKeys(leaf: String, aux: Int): List<Pair<String, Int>> {
        val out = ArrayList<Pair<String, Int>>(8)
        val variantAux = effectiveVariantAux(leaf, aux)
        if (leaf == "grass_block") {
            out.add("grass" to 0)
            out.add("grass_block" to 0)
        } else {
            out.add(leaf to variantAux)
            if (leaf == "grass") out.add("grass_block" to 0)
        }
        when (leaf) {
            "bricks" -> out.add("brick_block" to 0)
            "nether_bricks" -> out.add("nether_brick" to 0)
            "terracotta" -> out.add("hardened_clay" to 0)
            "stone_bricks" -> out.add("stonebrick" to 0)
            "mossy_stone_bricks" -> out.add("stonebrick" to 1)
            "cracked_stone_bricks" -> out.add("stonebrick" to 2)
            "chiseled_stone_bricks" -> out.add("stonebrick" to 3)
            "dandelion" -> out.add("yellow_flower" to 0)
            "sugar_cane" -> out.add("reeds" to 0)
            "cobweb" -> out.add("web" to 0)
            "lily_pad" -> out.add("waterlily" to 0)
            "dead_bush" -> out.add("deadbush" to 0)
            "wooden_stairs" -> out.add("oak_stairs" to 0)
            "cobblestone_stairs" -> out.add("stone_stairs" to 0)
            "end_stone_brick_stairs" -> out.add("end_brick_stairs" to 0)
            "prismarine_brick_stairs" -> out.add("prismarine_bricks_stairs" to 0)
            "silver_shulker_box" -> out.add("light_gray_shulker_box" to 0)
            "oak_planks" -> out.add("planks" to 0)
        }
        RED_FLOWER_NAMES.forEachIndexed { idx, flower ->
            if (leaf == flower) out.add("red_flower" to idx)
        }
        WOOD_NAMES.forEachIndexed { idx, wood ->
            if (leaf == "${wood}_planks") out.add("planks" to idx)
            if (leaf == "${wood}_slab" || leaf == "${wood}_stairs" ||
                leaf == "${wood}_fence" || leaf == "${wood}_fence_gate") out.add("planks" to idx)
        }
        COLOR_NAMES.forEachIndexed { idx, color ->
            if (leaf == "${color}_wool" || leaf == "${color}_carpet") out.add("wool" to idx)
            if (leaf == "${color}_concrete") out.add("concrete" to idx)
            if (leaf == "${color}_concrete_powder") out.add("concretePowder" to idx)
            if (leaf == "${color}_stained_glass") out.add("stained_glass" to idx)
            if (leaf == "${color}_shulker_box") out.add("shulker_box" to idx)
        }
        addDerivedShapeBase(leaf, out)
        return out
    }

    private fun effectiveVariantAux(leaf: String, aux: Int): Int {
        return when (leaf) {
            "wool", "concrete", "stained_glass", "shulker_box" -> aux and 15
            "planks" -> (aux and 7).coerceIn(0, WOOD_NAMES.lastIndex)
            "stonebrick" -> aux and 3
            "red_flower" -> aux.coerceIn(0, RED_FLOWER_NAMES.lastIndex)
            "monster_egg" -> aux.coerceIn(0, 5)
            "sponge" -> aux and 1
            else -> 0 // Orientation/half/powered bits on stairs, slabs, buttons, plates, banners, etc. must never index terrain arrays.
        }
    }

    private fun addDerivedShapeBase(leaf: String, out: ArrayList<Pair<String, Int>>) {
        if (leaf.contains("double_")) {
            val single = leaf.replace("double_", "").replace("__", "_").trimStart('_')
            if (single != leaf) out.add(single to 0)
        }
        if (leaf.endsWith("_double_slab")) {
            val single = leaf.removeSuffix("_double_slab") + "_slab"
            out.add(single to 0)
            val stem = leaf.removeSuffix("_double_slab")
            out.add(stem to 0)
            out.add("${stem}s" to 0)
            out.add("${stem}_planks" to 0)
            return
        }
        val suffixes = arrayOf("_stairs", "_slab", "_wall", "_fence_gate", "_fence", "_button", "_pressure_plate")
        for (suffix in suffixes) {
            if (!leaf.endsWith(suffix)) continue
            val stem = leaf.removeSuffix(suffix)
            out.add(stem to 0)
            out.add("${stem}s" to 0)
            out.add("${stem}_planks" to 0)
            out.add("${stem}_block" to 0)
            break
        }
    }

    private fun resolveFromBlockEntry(
        terrain: JSONObject,
        blockKey: String,
        entry: JSONObject,
        aux: Int
    ): Array<String?> {
        val preferCarried = blockKey in CARRIED_FIRST_BLOCKS
        val primary = if (preferCarried) entry.opt("carried_textures") ?: entry.opt("textures")
        else entry.opt("textures") ?: entry.opt("carried_textures")
        val fallback = entry.opt("textures")
        return Array(6) { face ->
            val texKey = extractFaceKey(primary, face) ?: extractFaceKey(fallback, face)
            if (texKey != null) resolveTerrainPath(terrain, texKey, aux) else null
        }
    }

    private fun extractFaceKey(value: Any?, face: Int): String? = when (value) {
        is String -> value
        is JSONObject -> {
            val faceName = FACE_NAMES[face]
            val candidate = when (face) {
                4 -> value.optString("down", "").ifEmpty { value.optString("up", "") }
                5 -> value.optString("up", "").ifEmpty { value.optString("down", "") }
                else -> value.optString(faceName, "")
                    .ifEmpty { value.optString("side", "") }
                    .ifEmpty { value.optString("north", "") }
                    .ifEmpty { value.optString("up", "") }
            }
            candidate.ifEmpty { null }
        }
        else -> null
    }

    private fun resolveTerrainPath(terrain: JSONObject, key: String, aux: Int): String? {
        val entry = terrain.optJSONObject(key) ?: return null
        val raw = entry.opt("textures") ?: return null
        val path = pickTextureString(raw, aux) ?: return null
        return if (path.startsWith("textures/")) path else "textures/blocks/$path"
    }

    private fun pickTextureString(value: Any?, aux: Int): String? = when (value) {
        is String -> value
        is JSONObject -> value.optString("path", "").ifEmpty { null }
        is JSONArray -> {
            if (value.length() == 0) null
            else {
                val idx = if (aux in 0 until value.length()) aux else 0
                pickTextureString(value.opt(idx), 0) ?: pickTextureString(value.opt(0), 0)
            }
        }
        else -> null
    }

    private fun stateHas(states: String, key: String, expected: String): Boolean {
        if (states.isEmpty()) return false
        var pos = states.indexOf(key)
        while (pos >= 0) {
            val eq = states.indexOf('=', pos + key.length)
            if (eq < 0) return false
            var start = eq + 1
            if (start < states.length && states[start] == '"') start++
            var end = start
            while (end < states.length && states[end] !in charArrayOf(',', ']', '"', '}')) end++
            if (states.substring(start, end) == expected) return true
            pos = states.indexOf(key, end)
        }
        return false
    }
}
