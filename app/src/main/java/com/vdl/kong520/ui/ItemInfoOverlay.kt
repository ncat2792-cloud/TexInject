package com.vdl.kong520.ui

import android.app.Activity
import android.graphics.Color
import android.graphics.Typeface
import android.text.TextUtils
import android.view.Gravity
import android.view.View
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.PopupWindow
import android.widget.TextView
import org.json.JSONObject

internal class ItemInfoOverlay(activity: Activity, message: (String) -> Unit) :
    HudOverlay(activity, "itemInfoHud", interval = 350, fadeMillis = 180, width = 250, message = message) {
    private val title = label(14f, true)
    private val rarity = label(11f, false)
    private val enchantments = label(11f, false)
    private val icons by lazy { ItemIcons(activity.assets) }
    private val icon = ImageView(activity).apply {
        visibility = View.GONE
        adjustViewBounds = true
    }
    private var iconRevision = -1L

    init {
        card.orientation = LinearLayout.HORIZONTAL
        card.background = KraftKit.hudSurface(activity, seed = 263L)
        card.elevation = dp(5).toFloat()
        card.setPadding(dp(11), dp(8), dp(11), dp(8))
        card.addView(icon, LinearLayout.LayoutParams(dp(42), dp(42)).apply {
            gravity = Gravity.CENTER_VERTICAL
            marginEnd = dp(9)
        })
        val copy = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            addView(title)
            addView(rarity)
            addView(enchantments)
        }
        card.addView(copy, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f).apply {
            gravity = Gravity.CENTER_VERTICAL
        })
        ModuleAppearance.observe(card) {
            card.background = KraftKit.hudSurface(activity, seed = 263L)
            title.setTextColor(KraftKit.ink(activity))
            enchantments.setTextColor(KraftKit.inkSecondary(activity))
        }
    }

    override fun show(window: PopupWindow) {
        window.showAtLocation(activity.window.decorView, Gravity.TOP or Gravity.START, dp(14), dp(136))
    }

    override fun frame(target: JSONObject): (() -> Unit)? {
        if (!target.getBoolean("ready")) return null
        val sample = target.getJSONObject("sample")
        if (sample.isNull("item")) return null
        val item = sample.getJSONObject("item")
        val rarityValue = if (item.isNull("rarity")) null else item.getJSONObject("rarity")
        val enchantmentText = enchantmentText(item.getJSONObject("enchantments"))
        val revision = target.optLong("iconRevision", 0)
        if (revision != iconRevision) {
            icons.invalidate()
            iconRevision = revision
        }
        val image = icons.get(item.getString("id"), item.optInt("aux", 0))
        return {
            val customName = if (item.isNull("customName")) "" else item.getString("customName")
            val name = customName.ifEmpty { item.getString("displayName").ifEmpty { item.getString("id").substringAfter(':') } }
            title.text = name
            title.setTextColor(KraftSurface.title(activity))
            if (rarityValue == null) {
                rarity.text = ""
                rarity.visibility = android.view.View.GONE
            } else {
                rarity.text = rarityName(rarityValue.getInt("effective"))
                rarity.setTextColor(rgb(rarityValue.getInt("tint")))
                rarity.visibility = android.view.View.VISIBLE
            }
            enchantments.text = enchantmentText
            enchantments.setTextColor(KraftSurface.body(activity))
            icon.setImageBitmap(image)
            icon.visibility = if (image == null) View.GONE else View.VISIBLE
        }
    }

    private fun enchantmentText(value: JSONObject): String {
        if (value.isNull("entries")) return "附魔数据不可用"
        val entries = value.getJSONArray("entries")
        if (entries.length() == 0) return "无附魔"
        return (0 until entries.length()).joinToString(" · ") { index ->
            val enchantment = entries.getJSONObject(index)
            val id = enchantment.getInt("id")
            val level = enchantment.getInt("level")
            "${enchantmentName(id)} ${roman(level)}"
        }
    }

    private fun enchantmentName(id: Int): String = when (id) {
        0 -> "保护"
        1 -> "火焰保护"
        2 -> "摔落保护"
        3 -> "爆炸保护"
        4 -> "弹射物保护"
        5 -> "荆棘"
        6 -> "水下呼吸"
        7 -> "水下速掘"
        8 -> "深海探索者"
        9 -> "锋利"
        10 -> "亡灵杀手"
        11 -> "节肢杀手"
        12 -> "击退"
        13 -> "火焰附加"
        14 -> "抢夺"
        15 -> "效率"
        16 -> "精准采集"
        17 -> "耐久"
        18 -> "时运"
        19 -> "力量"
        20 -> "冲击"
        21 -> "火矢"
        22 -> "无限"
        23 -> "海之眷顾"
        24 -> "饵钓"
        25 -> "冰霜行者"
        26 -> "经验修补"
        27 -> "绑定诅咒"
        28 -> "消失诅咒"
        29 -> "穿刺"
        30 -> "激流"
        31 -> "忠诚"
        32 -> "引雷"
        33 -> "多重射击"
        34 -> "穿透"
        35 -> "快速装填"
        36 -> "灵魂疾行"
        37 -> "迅捷潜行"
        else -> "附魔#$id"
    }

    private fun rarityName(value: Int) = rarityNames[value]

    private fun rgb(value: Int) = Color.rgb(value shr 16 and 0xff, value shr 8 and 0xff, value and 0xff)

    private fun roman(value: Int) = when (value) {
        1 -> "I"
        2 -> "II"
        3 -> "III"
        4 -> "IV"
        5 -> "V"
        else -> value.toString()
    }

    private fun label(size: Float, bold: Boolean) = TextView(activity).apply {
        textSize = size
        setSingleLine()
        ellipsize = TextUtils.TruncateAt.END
        if (bold) setTypeface(typeface, Typeface.BOLD)
    }

    private companion object {
        val rarityNames = arrayOf("普通", "不常见", "稀有", "史诗")
    }
}
