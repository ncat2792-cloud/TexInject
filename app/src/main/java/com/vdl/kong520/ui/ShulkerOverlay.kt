package com.vdl.kong520.ui

import android.app.Activity
import android.graphics.Bitmap
import android.graphics.Color
import android.graphics.Typeface
import android.text.TextUtils
import android.view.Gravity
import android.view.SurfaceView
import android.view.View
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.PopupWindow
import android.widget.TextView
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.feature.FeatureRegistry
import org.json.JSONObject

internal class ShulkerOverlay(activity: Activity, message: (String) -> Unit) :
    HudOverlay(activity, "shulkerPreview", interval = 450, fadeMillis = 140, width = 300, message = message) {
    private val icons by lazy { ItemIcons(activity.assets) }
    private val title = TextView(activity).apply {
        textSize = 13f
        typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
        setSingleLine()
        ellipsize = TextUtils.TruncateAt.END
    }
    private val occupied = TextView(activity).apply {
        textSize = 10f
        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
    }
    private val slots = Array(SLOT_COUNT) { Slot() }
    private var iconRevision = -1L
    private var nativeRevision = 0L
    private var latestData: Array<Item?>? = null
    private var gameSurface: SurfaceView? = null
    private val pos = IntArray(2)
    private val surfacePos = IntArray(2)

    init {
        card.setLayerType(View.LAYER_TYPE_HARDWARE, null)
        card.background = KraftKit.hudSurface(activity, seed = 257L)
        card.setPadding(dp(4), dp(4), dp(4), dp(4))
        card.elevation = dp(5).toFloat()
        val heading = LinearLayout(activity).apply {
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(4), dp(2), dp(4), dp(4))
            addView(title, LinearLayout.LayoutParams(0, -2, 1f))
            addView(occupied)
        }
        card.addView(heading)
        for (row in slots.asList().chunked(COLUMNS)) {
            val line = LinearLayout(activity)
            row.forEachIndexed { colIdx, slot ->
                val lp = LinearLayout.LayoutParams(0, dp(32), 1f).apply {
                    if (colIdx > 0) leftMargin = dp(1)
                    topMargin = dp(1)
                }
                line.addView(slot.view, lp)
            }
            card.addView(line)
        }
        card.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> syncNativeIcons() }
        ModuleAppearance.observe(card) {
            card.background = KraftKit.hudSurface(activity, seed = 257L)
            title.setTextColor(KraftKit.ink(activity))
            occupied.setTextColor(KraftKit.inkSecondary(activity))
            syncNativeIcons()
        }
    }

    override fun show(window: PopupWindow) {
        window.showAtLocation(activity.window.decorView, Gravity.TOP or Gravity.END, dp(16), dp(16))
        card.postOnAnimation { syncNativeIcons() }
    }

    override fun onHidden() {
        hideNativeIcons()
    }

    override fun frame(target: JSONObject): (() -> Unit)? {
        if (!target.getBoolean("isShulkerBox")) return null
        val revision = target.optLong("iconRevision", 0)
        if (revision != iconRevision) {
            icons.invalidate()
            iconRevision = revision
        }
        val nextNativeRev = target.optLong("nativeIconRevision", 0L)
        val items = target.getJSONArray("items")
        val data = arrayOfNulls<Item>(SLOT_COUNT)
        for (index in 0 until items.length()) {
            val raw = items.getJSONObject(index)
            val id = raw.getString("id")
            val aux = raw.getInt("aux")
            val name = raw.getString("label").ifEmpty { id.substringAfter(':') }
            data[raw.getInt("slot")] = Item(name, raw.getInt("count"), aux, icons.get(id, aux))
        }
        return {
            title.text = target.getString("title").ifEmpty { "潜影盒" }
            title.setTextColor(KraftSurface.title(activity))
            occupied.text = "${items.length()}/$SLOT_COUNT"
            occupied.setTextColor(KraftSurface.body(activity))
            val changed = nextNativeRev != nativeRevision
            nativeRevision = nextNativeRev
            latestData = data
            val mask = presentNativeIcons()
            for (index in slots.indices) slots[index].bind(index, data[index], (mask and (1 shl index)) != 0)
            if (changed && nextNativeRev != 0L) card.postOnAnimation { syncNativeIcons() }
        }
    }

    private fun syncNativeIcons() {
        val data = latestData ?: return
        if (nativeRevision == 0L || !card.isShown) return
        val mask = presentNativeIcons()
        for (index in slots.indices) slots[index].bind(index, data[index], (mask and (1 shl index)) != 0)
    }

    private fun hideNativeIcons() {
        if (nativeRevision == 0L) return
        nativeRevision = 0L
        latestData = null
        try {
            FeatureRegistry.action("shulkerPreview", "presentIcons", JSONObject().put("revision", 0))
        } catch (_: NativeFailure) {
        }
        slots.forEach { it.clearAperture() }
    }

    private fun presentNativeIcons(): Int {
        if (nativeRevision == 0L || !card.isShown) return 0
        val surface = gameSurface?.takeIf { it.isShown && it.holder.surface.isValid }
            ?: findGameSurfaceView(activity.window.decorView).also { gameSurface = it } ?: return 0
        val first = slots[0].icon
        if (surface.width <= 0 || surface.height <= 0 || first.width <= 0 || first.height <= 0) return 0
        surface.getLocationOnScreen(surfacePos)
        first.getLocationOnScreen(pos)
        val left = pos[0]
        val top = pos[1]
        slots[1].icon.getLocationOnScreen(pos)
        val dx = pos[0] - left
        slots[COLUMNS].icon.getLocationOnScreen(pos)
        val dy = pos[1] - top
        if (dx <= 0 || dy <= 0) return 0
        val sw = surface.width.toFloat()
        val sh = surface.height.toFloat()
        val args = JSONObject()
            .put("revision", nativeRevision)
            .put("x", (left - surfacePos[0] + first.paddingLeft) / sw)
            .put("y", (top - surfacePos[1] + first.paddingTop) / sh)
            .put("stepX", dx / sw)
            .put("stepY", dy / sh)
            .put("width", (first.width - first.paddingLeft - first.paddingRight) / sw)
            .put("height", (first.height - first.paddingTop - first.paddingBottom) / sh)
            .put("opacity", 1.0)
            .put("backdrop", KraftKit.slotColor(activity).toLong() and 0xFFFFFFFFL)
        return try {
            FeatureRegistry.action("shulkerPreview", "presentIcons", args).optInt("mask", 0)
        } catch (_: NativeFailure) {
            0
        }
    }

    private data class Item(val label: String, val count: Int, val aux: Int, val image: Bitmap?)

    private inner class Slot {
        val icon = ImageView(activity).apply { scaleType = ImageView.ScaleType.FIT_CENTER }
        private val label = TextView(activity).apply {
            textSize = 10f
            gravity = Gravity.CENTER
        }
        private val count = TextView(activity).apply {
            setTextColor(Color.WHITE)
            setTypeface(typeface, Typeface.BOLD)
            setShadowLayer(dp(1).toFloat(), 1f, 1f, Color.BLACK)
            setPadding(0, 0, dp(2), 0)
        }
        private var nativeAperture = false
        val view = FrameLayout(activity).apply {
            background = KraftSurface(activity, KraftSurface.Role.SLOT, deckled = false)
            addView(icon, FrameLayout.LayoutParams(dp(23), dp(23), Gravity.CENTER))
            addView(label)
            addView(count, FrameLayout.LayoutParams(-2, -2, Gravity.BOTTOM or Gravity.END))
        }

        fun clearAperture() {
            if (!nativeAperture) return
            nativeAperture = false
            icon.setImageDrawable(null)
        }

        fun bind(index: Int, item: Item?, nativeDrawn: Boolean) {
            val useNative = nativeDrawn && item != null
            if (useNative) {
                if (!nativeAperture) {
                    nativeAperture = true
                    icon.setImageDrawable(NativeItemAperture())
                }
                label.text = ""
            } else {
                nativeAperture = false
                icon.setImageBitmap(item?.image)
            }
            if (item == null) {
                label.text = ""
                count.text = ""
                view.contentDescription = "空槽位"
                return
            }
            if (!useNative) {
                label.setTextColor(KraftSurface.title(activity))
                label.text = if (item.image == null) item.label.take(2) else ""
            }
            count.textSize = if (item.count >= 100) 8f else 10f
            count.text = if (item.count > 1) item.count.toString() else ""
            val extra = if (item.aux == 0) "" else "，辅助值 ${item.aux}"
            view.contentDescription = "槽位 ${index + 1}，${item.label}，数量 ${item.count}$extra"
        }
    }

    private companion object {
        const val COLUMNS = 9
        const val SLOT_COUNT = COLUMNS * 3
    }
}
