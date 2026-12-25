package com.vdl.kong520.ui

import android.app.Activity
import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RectF
import android.graphics.Typeface
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.widget.LinearLayout
import android.widget.PopupWindow
import org.json.JSONObject
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.floor
import kotlin.math.max
import kotlin.math.sin

/** Bottom-right stacked kraft caption pills matching legacy SoundCompassUi layout. */
internal class SoundSubtitlesOverlay(activity: Activity, message: (String) -> Unit) :
    HudOverlay(activity, "soundSubtitles", interval = 120, fadeMillis = 320, width = 268, message = message) {
    private val captionView = SoundCaptionListView(activity)

    init {
        card.background = null
        card.setPadding(0, 0, 0, 0)
        card.addView(captionView, LinearLayout.LayoutParams(dp(268), dp(174)))
    }

    override fun show(window: PopupWindow) {
        window.showAtLocation(activity.window.decorView, Gravity.BOTTOM or Gravity.END, dp(16), dp(68))
    }

    override fun frame(target: JSONObject): (() -> Unit)? {
        val sounds = target.getJSONArray("sounds")
        if (sounds.length() == 0) return null
        val entries = List(minOf(MAX_ROWS, sounds.length())) { index ->
            val sound = sounds.getJSONObject(index)
            val prefix = if (!sound.getBoolean("spatial") || sound.isNull("angle")) "•" else arrow(sound.getDouble("angle"))
            val count = sound.optInt("count", 1)
            val suffix = if (count > 1) " ×$count" else ""
            val label = "$prefix  ${sound.getString("label")}$suffix"
            val category = sound.optString("category", "unknown")
            val strength = sound.optDouble("strength", 1.0).toFloat().coerceIn(0.35f, 1f)
            SoundCaptionListView.Row(label, category, strength)
        }
        return { captionView.bind(entries) }
    }

    private fun arrow(angle: Double): String {
        val sector = floor((angle + PI / 8.0) / (PI / 4.0)).toInt()
        return arrows[Math.floorMod(sector, 8)]
    }

    private companion object {
        const val MAX_ROWS = 5
        val arrows = arrayOf("↑", "↗", "→", "↘", "↓", "↙", "←", "↖")
    }
}

internal class SoundCaptionListView(context: Context) : View(context) {
    data class Row(val label: String, val category: String, val alpha: Float)

    private val density = resources.displayMetrics.density
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
        textSize = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, 12.5f, resources.displayMetrics)
    }
    private val rowRect = RectF()
    private var rows: List<Row> = emptyList()

    init { ModuleAppearance.observe(this) { invalidate() } }

    fun bind(values: List<Row>) {
        rows = values
        invalidate()
    }

    override fun onDraw(canvas: Canvas) {
        if (rows.isEmpty()) return
        val dark = KraftKit.dark(context)
        val rowHeight = 27f * density
        val rowGap = 5f * density
        val right = width - 2f * density
        val textLeftInset = 25f * density
        val textRightInset = 12f * density
        val maxTextWidth = width - textLeftInset - textRightInset - 4f * density
        val rad = 3f * density

        rows.forEachIndexed { index, row ->
            val bottom = height - 2f * density - index * (rowHeight + rowGap)
            val top = bottom - rowHeight
            if (top < 0f) return@forEachIndexed
            val display = fitLabel(row.label, maxTextWidth)
            val rowWidth = max(94f * density, paint.measureText(display) + textLeftInset + textRightInset)
                .coerceAtMost(width - 4f * density)
            val left = right - rowWidth
            rowRect.set(left, top, right, bottom)

            paint.style = Paint.Style.FILL
            paint.shader = KraftSurface.tileShader(KraftSurface.Role.HUD, dark)
            paint.alpha = (240 * row.alpha).toInt().coerceIn(0, 255)
            canvas.drawRoundRect(rowRect, rad, rad, paint)
            paint.shader = null
            paint.alpha = 255

            paint.style = Paint.Style.STROKE
            paint.strokeWidth = 2.6f * density
            paint.color = withAlpha(if (dark) 0xff080402.toInt() else 0xff4c3016.toInt(),
                ((if (dark) 62 else 34) * row.alpha).toInt())
            rowRect.inset(1.3f * density, 1.3f * density)
            canvas.drawRoundRect(rowRect, (rad - 0.8f * density).coerceAtLeast(0f), (rad - 0.8f * density).coerceAtLeast(0f), paint)
            rowRect.set(left, top, right, bottom)

            paint.strokeWidth = 1.1f * density
            paint.color = withAlpha(KraftKit.outline(context), (220 * row.alpha).toInt())
            canvas.drawRoundRect(rowRect, rad, rad, paint)

            paint.style = Paint.Style.FILL
            paint.color = withAlpha(categoryColor(row.category), (255 * row.alpha).toInt())
            canvas.drawCircle(left + 13f * density, top + rowHeight / 2f, 3.2f * density, paint)

            paint.color = withAlpha(KraftKit.ink(context), (255 * row.alpha).toInt())
            val baseline = top + (rowHeight - (paint.fontMetrics.ascent + paint.fontMetrics.descent)) / 2f
            canvas.drawText(display, left + textLeftInset, baseline, paint)
        }
    }

    private fun categoryColor(category: String): Int = when (category) {
        "combat", "hostile", "danger" -> KraftKit.vermilion(context)
        "ambient", "environment" -> KraftKit.mossOn(context)
        "ui", "block" -> KraftKit.brass(context)
        else -> KraftKit.ink(context)
    }

    private fun fitLabel(label: String, maxWidth: Float): String {
        if (paint.measureText(label) <= maxWidth) return label
        var end = label.length
        while (end > 1 && paint.measureText(label.substring(0, end) + "…") > maxWidth) end--
        return label.substring(0, end) + "…"
    }

    private fun withAlpha(color: Int, alpha: Int): Int =
        Color.argb(alpha.coerceIn(0, 255), Color.red(color), Color.green(color), Color.blue(color))
}

/** Circular fibrous kraft compass disc (no square box) with theme-aware directional blips. */
internal class SoundCompassOverlay(activity: Activity, message: (String) -> Unit) :
    HudOverlay(activity, "soundCompass", interval = 100, fadeMillis = 260, width = 128, message = message) {
    private val compass = SoundCompassView(activity)

    init {
        card.background = null
        card.setPadding(0, 0, 0, 0)
        card.addView(compass, LinearLayout.LayoutParams(dp(128), dp(128)))
        ModuleAppearance.observe(card) { compass.refreshPalette() }
    }

    override fun show(window: PopupWindow) {
        window.showAtLocation(activity.window.decorView, Gravity.BOTTOM or Gravity.CENTER_HORIZONTAL, 0, dp(104))
    }

    override fun frame(target: JSONObject): (() -> Unit) {
        val sounds = target.getJSONArray("sounds")
        val blips = List(sounds.length()) { index ->
            val sound = sounds.getJSONObject(index)
            SoundCompassView.Blip(sound.getDouble("angle"), sound.getDouble("strength").toFloat())
        }
        return { compass.bind(blips) }
    }
}

internal class SoundCompassView(context: Context) : View(context) {
    data class Blip(val angle: Double, val strength: Float)

    private val density = resources.displayMetrics.density
    private val marker = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
    private val centerDot = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = 1.4f * density
    }
    private val path = Path()
    private var blips: List<Blip> = emptyList()

    init { refreshPalette() }

    fun refreshPalette() {
        val dark = KraftKit.dark(context)
        background = KraftKit.compassDisc(context)
        centerDot.color = if (dark) Color.argb(190, 238, 217, 172) else KraftKit.ink(context)
        marker.color = if (dark) Color.rgb(235, 189, 96) else KraftKit.vermilion(context)
        invalidate()
    }

    fun bind(values: List<Blip>) {
        blips = values
        invalidate()
    }

    override fun onDraw(canvas: Canvas) {
        val centerX = width / 2f
        val centerY = height / 2f
        val outer = minOf(centerX, centerY) - 6f * density
        canvas.drawCircle(centerX, centerY, 3f * density, centerDot)
        for (blip in blips) drawBlip(canvas, centerX, centerY, outer, blip)
    }

    private fun drawBlip(canvas: Canvas, centerX: Float, centerY: Float, outer: Float, blip: Blip) {
        val directionX = sin(blip.angle).toFloat()
        val directionY = -cos(blip.angle).toFloat()
        val perpendicularX = -directionY
        val perpendicularY = directionX
        val tipX = centerX + directionX * (outer - 5f * density)
        val tipY = centerY + directionY * (outer - 5f * density)
        val baseX = centerX + directionX * (outer - 16f * density)
        val baseY = centerY + directionY * (outer - 16f * density)
        val halfWidth = 4.5f * density
        path.reset()
        path.moveTo(tipX, tipY)
        path.lineTo(baseX + perpendicularX * halfWidth, baseY + perpendicularY * halfWidth)
        path.lineTo(baseX - perpendicularX * halfWidth, baseY - perpendicularY * halfWidth)
        path.close()
        marker.alpha = (115f + 140f * blip.strength).toInt().coerceIn(0, 255)
        canvas.drawPath(path, marker)
    }
}
