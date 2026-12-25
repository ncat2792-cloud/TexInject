package com.vdl.kong520.ui

import android.app.Activity
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.text.TextUtils
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.LinearLayout
import android.widget.PopupWindow
import android.widget.TextView
import org.json.JSONObject

/** Compact click-through Jade target card matching legacy CrosshairBlockInfoUi layout. */
internal class CrosshairOverlay(activity: Activity, message: (String) -> Unit) :
    HudOverlay(activity, "crosshairBlockInfo", interval = 120, fadeMillis = 250, width = 188, message = message) {
    private val targetIcon = label(9f, Typeface.BOLD).apply {
        text = "▪"
        gravity = Gravity.CENTER
    }
    private val title = label(13f, Typeface.BOLD).apply {
        typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
    }
    private val state = label(8.5f, Typeface.BOLD).apply {
        setPadding(dp(4), 0, 0, 0)
        visibility = View.GONE
    }
    private val mark = label(10.5f, Typeface.BOLD).apply {
        gravity = Gravity.CENTER_VERTICAL
        setPadding(dp(4), 0, 0, 0)
    }
    private val subtitle = label(9.5f, Typeface.NORMAL)

    init {
        card.apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.TOP
            setPadding(dp(8), dp(7), dp(9), dp(7))
            elevation = dp(5).toFloat()
        }
        val titleRow = LinearLayout(activity).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            addView(title, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
            addView(state)
            addView(mark)
        }
        val details = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            addView(titleRow, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
            addView(subtitle, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = dp(2) })
        }
        card.addView(targetIcon, LinearLayout.LayoutParams(dp(16), dp(16)))
        card.addView(details, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { leftMargin = dp(6) })
        applyPalette()
        ModuleAppearance.observe(card) { applyPalette() }
    }

    override fun show(window: PopupWindow) {
        window.showAtLocation(activity.window.decorView, Gravity.TOP or Gravity.CENTER_HORIZONTAL, 0, dp(44))
    }

    override fun frame(target: JSONObject): () -> Unit = {
        if (target.getString("targetType") == "entity") entity(target) else block(target)
        state.visibility = if (state.text.isEmpty()) View.GONE else View.VISIBLE
        subtitle.visibility = if (subtitle.text.isEmpty()) View.GONE else View.VISIBLE
    }

    private fun applyPalette() {
        card.background = KraftKit.hudSurface(activity, seed = 233L)
        targetIcon.background = GradientDrawable().apply {
            cornerRadius = dp(3).toFloat()
            setColor(KraftKit.slotColor(activity))
            setStroke(dp(1).coerceAtLeast(1), KraftSurface.divider(activity))
        }
        targetIcon.setTextColor(KraftKit.vermilion(activity))
        title.setTextColor(KraftKit.ink(activity))
        state.setTextColor(KraftKit.inkSecondary(activity))
        subtitle.setTextColor(KraftKit.inkSecondary(activity))
    }

    private fun entity(target: JSONObject) {
        val entity = target.getJSONObject("entity")
        val player = entity.getBoolean("isPlayer")
        val type = if (player) "玩家" else target.getString("title").ifEmpty { entity.getString("type") }
        val label = entity.getString("displayName").replace(formatting, "").trim()
        targetIcon.text = if (player) "●" else "◇"
        title.text = label.ifEmpty { type }
        state.text = if (entity.getBoolean("healthKnown")) {
            "♥ ${entity.getInt("health")}/${entity.getInt("maxHealth")}"
        } else if (player) "玩家" else "实体"
        val growth = entity.getInt("juvenileGrowUpSeconds")
        val cooldown = entity.getInt("breedCooldownSeconds")
        val progress = when {
            growth > 0 -> "成年倒计时 " + time(growth)
            entity.getBoolean("isBaby") -> "未成年"
            cooldown > 0 -> "繁殖冷却 " + time(cooldown)
            entity.getBoolean("canBreed") -> "可繁殖"
            else -> ""
        }
        subtitle.text = listOf(type.takeIf { label.isNotEmpty() }, progress).filterNotNull().filter(String::isNotEmpty).joinToString(" · ")
        mark.visibility = View.GONE
    }

    private fun block(target: JSONObject) {
        val block = target.getJSONObject("block")
        val mining = target.getJSONObject("mining")
        val hand = target.getJSONObject("held")
        val name = block.getString("id").substringAfter(':')
        targetIcon.text = "◆"
        title.text = target.getString("title").ifEmpty { name }
        state.text = blockState(name, block.getInt("aux"))
        val held = if (hand.getBoolean("empty")) "空手" else target.getString("itemName").ifEmpty { "其他物品" }
        val tool = tools.getValue(mining.getString("preferredTool"))
        val tier = mining.getString("minimumTier")
        val recommended = if (tier == "none") tool else tiers.getValue(tier) + tool + "+"
        subtitle.text = if (mining.getBoolean("unbreakable")) "不可破坏" else "推荐 $recommended · 持 $held"
        mark.visibility = View.VISIBLE
        mark.text = when (mining.getString("verdict")) {
            "can_harvest", "hand_ok" -> "✓"
            "unbreakable" -> "⊘"
            "tool_required", "cannot_harvest" -> "✕"
            else -> "?"
        }
        val dark = KraftKit.dark(activity)
        mark.setTextColor(when (mark.text) {
            "✓" -> if (dark) 0xff5d8a56.toInt() else 0xff3f5e3b.toInt()
            "?" -> if (dark) 0xffc89b54.toInt() else 0xff8f6522.toInt()
            else -> if (dark) 0xffe26b56.toInt() else 0xffb32d22.toInt()
        })
    }

    private fun blockState(name: String, aux: Int): String {
        val stage = aux and 7
        val level = aux and 15
        val powered = aux and 8 != 0
        return when (name) {
            "wheat", "carrots", "potatoes", "pumpkin_stem", "melon_stem" -> crop(stage, 7)
            "beetroot", "beetroots" -> when (stage) { 0 -> crop(0, 3); 3 -> crop(1, 3); 4 -> crop(2, 3); 7 -> crop(3, 3); else -> "" }
            "nether_wart" -> crop(aux and 3, 3)
            "farmland" -> if (stage == 0) "干燥" else "湿 $stage/7"
            "lit_furnace", "lit_blast_furnace", "lit_smoker" -> "燃烧中"
            "lit_redstone_lamp" -> "已点亮"
            "powered_repeater", "powered_comparator" -> "通电"
            "water", "flowing_water" -> if (level == 0) "水源" else "水位 $level"
            "lava", "flowing_lava" -> if (level == 0) "岩浆源" else "岩浆 $level"
            "lever", "golden_rail", "powered_rail", "detector_rail", "activator_rail" -> if (powered) "通电" else ""
            "chest", "trapped_chest", "ender_chest", "barrel", "hopper", "dispenser", "dropper", "furnace",
            "blast_furnace", "smoker", "brewing_stand", "crafter", "shulker_box" -> "容器"
            else -> when {
                name.endsWith("_shulker_box") -> "容器"
                name.endsWith("_button") && powered -> "通电"
                name.endsWith("weighted_pressure_plate") && level > 0 -> "强度 $level"
                name.endsWith("pressure_plate") && level > 0 -> "触发"
                name.endsWith("trapdoor") && powered -> "开启"
                name.endsWith("fence_gate") && aux and 4 != 0 -> "开启"
                (name.endsWith("_door") || name == "door") && aux and 12 == 4 -> "开启"
                else -> ""
            }
        }
    }

    private fun crop(age: Int, limit: Int) = if (age == limit) "成熟" else "生长 $age/$limit"
    private fun time(seconds: Int) = "${seconds / 60}:${(seconds % 60).toString().padStart(2, '0')}"

    private fun label(size: Float, style: Int) = TextView(activity).apply {
        textSize = size
        typeface = Typeface.create("sans-serif", style)
        includeFontPadding = false
        maxLines = 1
        ellipsize = TextUtils.TruncateAt.END
    }

    private companion object {
        val formatting = Regex("\u00a7.")
        val tools = mapOf("pickaxe" to "镐", "axe" to "斧", "shovel" to "锹", "hoe" to "锄", "sword" to "剑", "shears" to "剪刀", "none" to "徒手")
        val tiers = mapOf("wood" to "木", "stone" to "石", "iron" to "铁", "diamond" to "钻石")
    }
}
