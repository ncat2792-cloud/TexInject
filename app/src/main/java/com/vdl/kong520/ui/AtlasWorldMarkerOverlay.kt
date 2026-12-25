package com.vdl.kong520.ui

import android.app.Activity
import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.widget.PopupWindow
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.charset.StandardCharsets
import java.util.Locale
import kotlin.math.exp
import kotlin.math.max
import kotlin.math.roundToInt

private const val IDLE_ICON_ALPHA = 0.38f
private const val FOCUS_SPEED_PER_SEC = 14f
private const val LABEL_ALPHA_THRESHOLD = 0.04f

/** Full-screen non-touchable HUD projecting Atlas markers into 3D world space with gaze reveal. */
internal class AtlasWorldMarkerOverlay(
    private val activity: Activity,
    private val icons: AtlasIcons
) {
    private val ui: Context = KraftScale.context(activity)

    private data class ProjectedMarker(
        val id: String,
        val name: String,
        val icon: String,
        val x: Int,
        val y: Int,
        val z: Int,
        val dist: Double,
        val sx: Float,
        val sy: Float,
        val gaze: Float
    )

    private val markerView = MarkerCanvasView(ui, icons)
    private val decodeBuffer = ArrayList<ProjectedMarker>(16)
    private var stringScratch = ByteArray(128)
    private val popup = PopupWindow(markerView, MATCH_PARENT, MATCH_PARENT, false).apply {
        setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
        isTouchable = false
        isFocusable = false
        isOutsideTouchable = false
        isClippingEnabled = false
    }

    private fun readUtf8(bytes: ByteBuffer): String {
        val len = bytes.short.toInt() and 0xffff
        if (len == 0) return ""
        if (stringScratch.size < len) stringScratch = ByteArray(len)
        bytes.get(stringScratch, 0, len)
        return String(stringScratch, 0, len, StandardCharsets.UTF_8)
    }

    fun render(bytes: ByteBuffer, frameTimeNanos: Long) {
        bytes.order(ByteOrder.LITTLE_ENDIAN)
        bytes.rewind()
        if (bytes.remaining() < 5) {
            markerView.clear()
            return
        }
        val ready = bytes.get() != 0.toByte()
        val count = bytes.int
        if (!ready || count <= 0) {
            markerView.clear()
            return
        }
        decodeBuffer.clear()
        decodeBuffer.ensureCapacity(count)
        for (i in 0 until count) {
            val x = bytes.int
            val y = bytes.int
            val z = bytes.int
            val dist = bytes.float.toDouble()
            val sx = bytes.float
            val sy = bytes.float
            val gaze = bytes.float
            val id = readUtf8(bytes)
            val name = readUtf8(bytes)
            val icon = readUtf8(bytes)
            decodeBuffer.add(ProjectedMarker(id, name, icon, x, y, z, dist, sx, sy, gaze))
        }
        show()
        markerView.update(decodeBuffer, frameTimeNanos)
    }

    fun hide() {
        markerView.clear()
        if (popup.isShowing) popup.dismiss()
    }

    private fun show() {
        if (popup.isShowing || activity.isFinishing || activity.isDestroyed) return
        val decor = activity.window.decorView
        if (decor.windowToken == null) return
        popup.showAtLocation(decor, Gravity.NO_GRAVITY, 0, 0)
    }

    private class MarkerCanvasView(context: Context, private val icons: AtlasIcons) : View(context) {
        private val density = context.resources.displayMetrics.density
        private val iconPaint = Paint(Paint.ANTI_ALIAS_FLAG or Paint.FILTER_BITMAP_FLAG)
        private val haloPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val pillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val borderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 1.0f * density
        }
        private val namePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            textAlign = Paint.Align.CENTER
            textSize = 11.5f * density
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        }
        private val coordPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            textAlign = Paint.Align.CENTER
            textSize = 9.5f * density
            typeface = Typeface.MONOSPACE
        }
        private val iconBox = RectF()
        private val pillRect = RectF()
        private val focusMap = HashMap<String, Float>()
        private val activeIds = HashSet<String>()
        private val markers = ArrayList<ProjectedMarker>(16)
        private val drawOrder = Comparator<ProjectedMarker> { a, b ->
            val fa = focusMap[a.id] ?: 0f
            val fb = focusMap[b.id] ?: 0f
            val c = fa.compareTo(fb)
            if (c != 0) c else b.dist.compareTo(a.dist)
        }
        private var lastFrameNanos = 0L

        fun clear() {
            if (markers.isEmpty() && focusMap.isEmpty()) return
            markers.clear()
            focusMap.clear()
            lastFrameNanos = 0L
            invalidate()
        }

        fun update(next: List<ProjectedMarker>, frameTimeNanos: Long) {
            val rawDt = (frameTimeNanos - lastFrameNanos) / 1_000_000_000f
            val dt = if (lastFrameNanos == 0L || rawDt <= 0f || rawDt > 0.1f) 1f / 60f else rawDt
            lastFrameNanos = frameTimeNanos
            // Frame-rate-independent smoothing keeps gaze fade consistent across 60/90/120Hz displays.
            val blend = 1f - exp(-dt * FOCUS_SPEED_PER_SEC)
            activeIds.clear()
            markers.clear()
            for (m in next) {
                activeIds.add(m.id)
                val prev = focusMap[m.id] ?: m.gaze
                focusMap[m.id] = prev + (m.gaze - prev) * blend
                markers.add(m)
            }
            focusMap.keys.retainAll(activeIds)
            // Draw farthest markers first so closer or gazed markers stay legible on top.
            markers.sortWith(drawOrder)
            invalidate()
        }

        override fun onDraw(canvas: Canvas) {
            if (markers.isEmpty() || width <= 0 || height <= 0) return
            val dark = ModuleAppearance.isDark(context)
            val pillBg = if (dark) 0x00241e18 else 0x00f6ecd8
            val pillBorder = if (dark) 0x008a6d4b else 0x008a6540
            val titleRgb = if (dark) 0x00f3e6cf else 0x002d2219
            val coordRgb = if (dark) 0x00cbb698 else 0x005d4a38

            for (m in markers) {
                val px = m.sx * width
                val py = m.sy * height
                val focus = focusMap[m.id] ?: 0f
                val iconAlpha = ((IDLE_ICON_ALPHA + (1f - IDLE_ICON_ALPHA) * focus) * 255f).roundToInt()
                val scale = 1f + 0.15f * focus
                val half = 11f * density * scale

                haloPaint.style = Paint.Style.FILL
                haloPaint.color = (if (dark) 0x0016100b else 0x00fcf2d6) or (((0.36f + 0.44f * focus) * 255f).roundToInt() shl 24)
                canvas.drawCircle(px, py, half + 2.5f * density, haloPaint)

                val img = icons.image(m.icon)
                if (img != null) {
                    iconBox.set(px - half, py - half, px + half, py + half)
                    iconPaint.alpha = iconAlpha
                    canvas.drawBitmap(img, null, iconBox, iconPaint)
                } else {
                    val r = 5.5f * density * scale
                    iconPaint.style = Paint.Style.FILL
                    iconPaint.color = 0x00c04028 or (iconAlpha shl 24)
                    canvas.drawCircle(px, py, r, iconPaint)
                    iconPaint.style = Paint.Style.STROKE
                    iconPaint.strokeWidth = 1.5f * density
                    iconPaint.color = 0x00fcf2d6 or (iconAlpha shl 24)
                    canvas.drawCircle(px, py, r, iconPaint)
                }

                if (focus <= LABEL_ALPHA_THRESHOLD) continue
                val textAlpha = (focus * 255f).roundToInt()
                val bgAlpha = (focus * 224f).roundToInt()
                val coordText = String.format(Locale.ROOT, "%d, %d, %d · %dm", m.x, m.y, m.z, m.dist.roundToInt())
                val titleW = namePaint.measureText(m.name)
                val coordW = coordPaint.measureText(coordText)
                val padX = 7f * density
                val padY = 4f * density
                val boxW = max(titleW, coordW) + padX * 2f
                val line1H = namePaint.fontSpacing
                val line2H = coordPaint.fontSpacing
                val boxH = line1H + line2H + padY * 1.6f
                val top = py + half + 5f * density
                pillRect.set(px - boxW * 0.5f, top, px + boxW * 0.5f, top + boxH)

                pillPaint.color = pillBg or (bgAlpha shl 24)
                canvas.drawRoundRect(pillRect, 4f * density, 4f * density, pillPaint)
                borderPaint.color = pillBorder or (textAlpha shl 24)
                canvas.drawRoundRect(pillRect, 4f * density, 4f * density, borderPaint)

                namePaint.color = titleRgb or (textAlpha shl 24)
                coordPaint.color = coordRgb or (textAlpha shl 24)
                val titleY = top + padY - namePaint.ascent()
                val coordY = titleY + line2H
                canvas.drawText(m.name, px, titleY, namePaint)
                canvas.drawText(coordText, px, coordY, coordPaint)
            }
        }
    }
}
