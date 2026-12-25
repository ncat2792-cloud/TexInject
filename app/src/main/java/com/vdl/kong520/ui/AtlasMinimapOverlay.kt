package com.vdl.kong520.ui

import android.app.Activity
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.PopupWindow
import android.widget.TextView
import com.vdl.kong520.settings.SettingsStore
import org.json.JSONObject
import java.util.Locale
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.floor
import kotlin.math.sin

private const val MINIMAP_SIZE_DP = 132
private const val MINIMAP_RASTER_PX = 256
private const val MINIMAP_PIXELS_PER_CELL = 7.5
private const val MINIMAP_MARGIN_DP = 10
private const val MINIMAP_BLOCKS_PER_CELL = 4.0
private const val MINIMAP_ISO = 0.7071067811865475
private const val MINIMAP_PITCH = 0.56
private const val MINIMAP_RISE = 0.18

/** Floating non-touchable parchment minimap shown in-game when Memory Atlas is enabled. */
internal class AtlasMinimapOverlay(
    private val activity: Activity,
    private val icons: AtlasIcons
) {
    private val ui: Context = KraftScale.context(activity)
    private fun dp(value: Int) = KraftKit.dp(ui, value)

    private data class Pin(val x: Double, val y: Double, val z: Double, val icon: String)

    private val mapView = MinimapView(ui, icons)
    private val caption = TextView(ui).apply {
        textSize = 9.5f
        typeface = Typeface.MONOSPACE
        gravity = Gravity.CENTER
        setSingleLine(true)
        setTextColor(KraftKit.ink(ui))
        setPadding(dp(4), dp(2), dp(4), dp(2))
    }

    private val card = LinearLayout(ui).apply {
        orientation = LinearLayout.VERTICAL
        background = KraftKit.hudSurface(ui, seed = 211L)
        setPadding(dp(4), dp(4), dp(4), dp(3))
        val mapBox = FrameLayout(ui).apply {
            addView(mapView, FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
        }
        addView(mapBox, LinearLayout.LayoutParams(dp(MINIMAP_SIZE_DP), dp(MINIMAP_SIZE_DP)))
        addView(caption, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
    }

    private val popup = PopupWindow(card, WRAP_CONTENT, WRAP_CONTENT, false).apply {
        setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
        isTouchable = false
        isFocusable = false
    }

    fun request(): JSONObject {
        val atlas = SettingsStore.open(activity).atlas
        return JSONObject()
            .put("width", MINIMAP_RASTER_PX)
            .put("height", MINIMAP_RASTER_PX)
            .put("pixelsPerCell", MINIMAP_PIXELS_PER_CELL)
            .put("mode", atlas.mode)
            .put("fadeMinutes", atlas.fadeMinutes)
            .put("dark", ModuleAppearance.isDark(ui))
            .put("details", true)
            .put("contours", atlas.mode == AtlasMode.PLAN.name)
            .put("survey", true)
            .put("viewing", false)
    }

    fun render(data: JSONObject, bitmap: Bitmap?) {
        if (!data.getBoolean("ready") || bitmap == null || (data.has("hudVisible") && !data.getBoolean("hudVisible"))) {
            hide()
            return
        }
        val atlas = SettingsStore.open(activity).atlas
        val mode = AtlasMode.entries.find { it.name == atlas.mode } ?: AtlasMode.RELIEF
        val pageLayer = data.getInt("pageLayer")
        val pins = if (atlas.markers && data.has("markers")) {
            val arr = data.getJSONArray("markers")
            buildList(arr.length()) {
                for (i in 0 until arr.length()) {
                    val m = arr.getJSONObject(i)
                    if (m.getInt("layer") != pageLayer) continue
                    add(Pin(m.getInt("x") + 0.5, m.getInt("y").toDouble(), m.getInt("z") + 0.5, m.getString("icon")))
                }
            }
        } else {
            emptyList()
        }
        mapView.update(
            next = bitmap,
            nextYaw = data.getDouble("yaw"),
            nextMode = mode,
            nextCenterX = data.getDouble("centerX"),
            nextCenterZ = data.getDouble("centerZ"),
            nextRefY = data.getDouble("referenceY"),
            nextPpc = data.getDouble("pixelsPerCell"),
            nextRasterW = data.getInt("rasterWidth"),
            nextRasterH = data.getInt("rasterHeight"),
            nextPins = pins
        )
        val x = floor(data.getDouble("x")).toInt()
        val z = floor(data.getDouble("z")).toInt()
        val layer = layerShortTitle(data.getInt("layer"))
        caption.text = String.format(Locale.ROOT, "%s · %d, %d", layer, x, z)
        show()
    }

    fun hide() {
        if (popup.isShowing) popup.dismiss()
    }

    private fun show() {
        if (popup.isShowing || activity.isFinishing || activity.isDestroyed) return
        val decor = activity.window.decorView
        if (decor.windowToken == null) return
        popup.showAtLocation(decor, Gravity.TOP or Gravity.START, dp(MINIMAP_MARGIN_DP), dp(MINIMAP_MARGIN_DP))
    }

    private fun layerShortTitle(id: Int) = when (id) {
        10000 -> "地表"
        10002 -> "末地"
        10003 -> "顶层"
        else -> "Y${id * 16}"
    }

    private class MinimapView(context: Context, private val icons: AtlasIcons) : View(context) {
        private val density = context.resources.displayMetrics.density
        private val bitmapPaint = Paint(Paint.FILTER_BITMAP_FLAG)
        private val iconPaint = Paint(Paint.ANTI_ALIAS_FLAG or Paint.FILTER_BITMAP_FLAG)
        private val dstRect = Rect()
        private val iconBox = RectF()
        private val borderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 1.2f * density
            color = 0xaa7a5a3a.toInt()
        }
        private val arrowPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            strokeJoin = Paint.Join.ROUND
        }
        private val arrow = Path().apply {
            val r = 6.5f * density
            moveTo(0f, -r)
            lineTo(-r * 0.64f, r * 0.58f)
            lineTo(0f, r * 0.22f)
            lineTo(r * 0.64f, r * 0.58f)
            close()
        }
        private var bitmap: Bitmap? = null
        private var yaw = 0.0
        private var mode = AtlasMode.RELIEF
        private var centerX = 0.0
        private var centerZ = 0.0
        private var refY = 0.0
        private var ppc = MINIMAP_PIXELS_PER_CELL
        private var rasterW = MINIMAP_RASTER_PX
        private var rasterH = MINIMAP_RASTER_PX
        private var pins: List<Pin> = emptyList()

        fun update(
            next: Bitmap,
            nextYaw: Double,
            nextMode: AtlasMode,
            nextCenterX: Double,
            nextCenterZ: Double,
            nextRefY: Double,
            nextPpc: Double,
            nextRasterW: Int,
            nextRasterH: Int,
            nextPins: List<Pin>
        ) {
            bitmap = next
            yaw = nextYaw
            mode = nextMode
            centerX = nextCenterX
            centerZ = nextCenterZ
            refY = nextRefY
            ppc = nextPpc
            rasterW = nextRasterW
            rasterH = nextRasterH
            pins = nextPins
            invalidate()
        }

        private fun project(bx: Double, by: Double, bz: Double): Pair<Float, Float> {
            val dx = (bx - centerX) / MINIMAP_BLOCKS_PER_CELL
            val dz = (bz - centerZ) / MINIMAP_BLOCKS_PER_CELL
            val sxUnits = if (mode == AtlasMode.PLAN) dx else (dx - dz) * MINIMAP_ISO
            val syUnits = if (mode == AtlasMode.PLAN) dz else (dx + dz) * MINIMAP_ISO * MINIMAP_PITCH
            val lift = if (mode == AtlasMode.RELIEF) (by - refY) * MINIMAP_RISE else 0.0
            val scaleX = ppc * width / rasterW
            val scaleY = ppc * height / rasterH
            val px = (width * 0.5 + sxUnits * scaleX).toFloat()
            val py = (height * 0.5 + (syUnits - lift) * scaleY).toFloat()
            return px to py
        }

        private fun drawPins(canvas: Canvas) {
            if (pins.isEmpty()) return
            val half = 6.5f * density
            val margin = half + 2f * density
            for (pin in pins) {
                val (px, py) = project(pin.x, pin.y, pin.z)
                if (px < -margin || px > width + margin || py < -margin || py > height + margin) continue
                val img = icons.image(pin.icon)
                if (img != null) {
                    iconBox.set(px - half, py - half, px + half, py + half)
                    iconPaint.style = Paint.Style.FILL
                    iconPaint.color = 0x5522160c
                    canvas.drawCircle(px, py + 0.8f * density, half * 0.92f, iconPaint)
                    canvas.drawBitmap(img, null, iconBox, iconPaint)
                } else {
                    val r = 3.8f * density
                    iconPaint.style = Paint.Style.FILL
                    iconPaint.color = 0xffc04028.toInt()
                    canvas.drawCircle(px, py, r, iconPaint)
                    iconPaint.style = Paint.Style.STROKE
                    iconPaint.strokeWidth = 1.2f * density
                    iconPaint.color = 0xfffcf2d6.toInt()
                    canvas.drawCircle(px, py, r, iconPaint)
                }
            }
        }

        override fun onDraw(canvas: Canvas) {
            val bmp = bitmap ?: return
            dstRect.set(0, 0, width, height)
            canvas.drawBitmap(bmp, null, dstRect, bitmapPaint)
            drawPins(canvas)
            val angle = Math.toRadians(yaw)
            val east = -sin(angle)
            val south = cos(angle)
            val heading = if (mode == AtlasMode.PLAN) atan2(east, -south)
            else atan2((east - south) * MINIMAP_ISO, -((east + south) * MINIMAP_ISO * MINIMAP_PITCH))
            canvas.save()
            canvas.translate(width * 0.5f, height * 0.5f)
            canvas.rotate(Math.toDegrees(heading).toFloat())
            arrowPaint.style = Paint.Style.STROKE
            arrowPaint.color = 0xffe3caa0.toInt()
            arrowPaint.strokeWidth = 2.0f * density
            canvas.drawPath(arrow, arrowPaint)
            arrowPaint.style = Paint.Style.FILL
            arrowPaint.color = 0xff3f5e3b.toInt()
            canvas.drawPath(arrow, arrowPaint)
            canvas.restore()
            canvas.drawRect(0.6f * density, 0.6f * density, width - 0.6f * density, height - 0.6f * density, borderPaint)
        }
    }
}
