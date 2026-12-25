package com.vdl.kong520.ui

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapShader
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ColorFilter
import android.graphics.DashPathEffect
import android.graphics.Outline
import android.graphics.Paint
import android.graphics.Path
import android.graphics.PixelFormat
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.drawable.Drawable
import kotlin.math.cos
import kotlin.math.floor
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min
import kotlin.math.sin

/**
 * Vintage unbleached coarse kraft paper drawable backed by cached 256x256 seamless
 * wood-pulp BitmapShaders and cached deckled edge paths (allocation-free onDraw).
 */
internal class KraftSurface(
    private val context: Context,
    private val role: Role = Role.HUD,
    private val deckled: Boolean = true,
    private val fillAlpha: Int = 242,
    private val seed: Long = 211,
    private val cornerRadiusDp: Float = 2f,
    private val strokeColor: Int? = null,
    private val strokeWidthDp: Float = 1.1f,
    private val innerDashedColor: Int? = null,
    private val cornerBracketsColor: Int? = null,
    private val tearJitterDp: Float = 1.6f,
    private val tearEdgesMask: Int = EDGE_ALL
) : Drawable() {
    enum class Role(val light: Int, val dark: Int, val roughness: Float) {
        SHEET(0xffd0b080.toInt(), 0xff31261e.toInt(), 1.0f),
        CARD(0xffddc195.toInt(), 0xff3f3126.toInt(), 0.94f),
        SLOT(0xffba9664.toInt(), 0xff241c15.toInt(), 0.85f),
        DEEP(0xffb38c58.toInt(), 0xff2a2018.toInt(), 0.96f),
        HUD(0xffd8bc8e.toInt(), 0xff352920.toInt(), 0.92f)
    }

    private val density = context.resources.displayMetrics.density
    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
    private val vignettePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val highlightPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = max(1f, 1.1f * density)
    }
    private val strokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = max(1f, strokeWidthDp * density)
    }
    private val dashPaint = innerDashedColor?.let { col ->
        Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = max(1f, density)
            color = col
            pathEffect = DashPathEffect(floatArrayOf(5f * density, 3.5f * density), 0f)
        }
    }
    private val bracketPaint = cornerBracketsColor?.let { col ->
        Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = max(1.5f, 1.5f * density)
            color = col
        }
    }
    private val shapePath = Path()
    private val tempRect = RectF()
    private var cachedWidth = -1
    private var cachedHeight = -1
    private var cachedDark: Boolean? = null
    private var opacity = 255

    override fun onBoundsChange(bounds: Rect) {
        super.onBoundsChange(bounds)
        rebuildPath(bounds)
    }

    private fun rebuildPath(b: Rect) {
        val w = b.width()
        val h = b.height()
        if (w <= 0 || h <= 0) return
        cachedWidth = w
        cachedHeight = h
        shapePath.reset()
        val pad = if (deckled) max(1.5f, tearJitterDp * density) else max(0.5f, strokeWidthDp * density * 0.5f)
        val l = b.left + pad
        val t = b.top + pad
        val r = b.right - pad
        val bt = b.bottom - pad
        if (r <= l || bt <= t) return

        if (!deckled) {
            val rad = cornerRadiusDp * density
            tempRect.set(l, t, r, bt)
            shapePath.addRoundRect(tempRect, rad, rad, Path.Direction.CW)
            return
        }

        val rng = FastRng((seed.toInt()) xor (w * 31) xor (h * 97))
        val jitter = tearJitterDp * density
        val step = max(6f * density, min(w, h) / 14f).coerceAtMost(11f * density)

        fun addEdge(ax: Float, ay: Float, bx: Float, by: Float, nx: Float, ny: Float, active: Boolean, moveFirst: Boolean) {
            val dist = hypot((bx - ax).toDouble(), (by - ay).toDouble()).toFloat()
            val segments = max(2, (dist / step).toInt())
            var drift = 0f
            for (i in 0 until segments) {
                val frac = i.toFloat() / segments
                var px = ax + (bx - ax) * frac
                var py = ay + (by - ay) * frac
                if (active && i in 1 until segments) {
                    drift = drift * 0.52f + (rng.nextFloat() * 2f - 1f) * 0.85f
                    val offset = (drift * jitter + (rng.nextFloat() * 2f - 1f) * jitter * 0.42f)
                        .coerceIn(-jitter, jitter)
                    px += nx * offset
                    py += ny * offset
                }
                if (moveFirst && i == 0) shapePath.moveTo(px, py) else shapePath.lineTo(px, py)
            }
        }

        addEdge(l, t, r, t, 0f, -1f, (tearEdgesMask and EDGE_TOP) != 0, moveFirst = true)
        addEdge(r, t, r, bt, 1f, 0f, (tearEdgesMask and EDGE_RIGHT) != 0, moveFirst = false)
        addEdge(r, bt, l, bt, 0f, 1f, (tearEdgesMask and EDGE_BOTTOM) != 0, moveFirst = false)
        addEdge(l, bt, l, t, -1f, 0f, (tearEdgesMask and EDGE_LEFT) != 0, moveFirst = false)
        shapePath.close()
    }

    private fun syncThemeIfNeeded() {
        val isDark = dark(context)
        if (cachedDark == isDark) return
        cachedDark = isDark
        fillPaint.shader = tileShader(role, isDark)
        fillPaint.alpha = fillAlpha * opacity / 255
        vignettePaint.color = if (isDark) 0x4a080402 else 0x264c3016
        highlightPaint.color = if (isDark) 0x4c8a7056 else 0x6ef7e6c4
        strokePaint.color = strokeColor ?: if (isDark) 0xff66503d.toInt() else 0xff7a5a3a.toInt()
        strokePaint.alpha = opacity
    }

    override fun draw(canvas: Canvas) {
        val b = bounds
        if (b.width() <= 0 || b.height() <= 0) return
        if (b.width() != cachedWidth || b.height() != cachedHeight) rebuildPath(b)
        syncThemeIfNeeded()

        canvas.drawPath(shapePath, fillPaint)

        if (role != Role.SHEET || deckled) {
            val saved = canvas.save()
            canvas.clipPath(shapePath)
            val vigWidth = min(b.width(), b.height()) * 0.14f
            vignettePaint.strokeWidth = vigWidth.coerceIn(4f * density, 16f * density)
            canvas.drawPath(shapePath, vignettePaint)
            canvas.drawPath(shapePath, highlightPaint)
            canvas.restoreToCount(saved)
        }

        if (strokeWidthDp > 0f && (strokeColor != null || role != Role.SHEET)) {
            canvas.drawPath(shapePath, strokePaint)
        }

        dashPaint?.let { paint ->
            val inset = (if (deckled) tearJitterDp + 4.5f else 4.5f) * density
            if (b.width() > inset * 2.5f && b.height() > inset * 2.5f) {
                canvas.drawRect(b.left + inset, b.top + inset, b.right - inset, b.bottom - inset, paint)
            }
        }

        bracketPaint?.let { bp ->
            val inset = (if (deckled) tearJitterDp + 6f else 6f) * density
            val arm = (10f * density).coerceAtMost(min(b.width(), b.height()) * 0.2f)
            val l = b.left + inset
            val t = b.top + inset
            val r = b.right - inset
            val bt = b.bottom - inset
            if (r > l + arm * 2f && bt > t + arm * 2f) {
                canvas.drawLine(l, t, l + arm, t, bp); canvas.drawLine(l, t, l, t + arm, bp)
                canvas.drawLine(r, t, r - arm, t, bp); canvas.drawLine(r, t, r, t + arm, bp)
                canvas.drawLine(l, bt, l + arm, bt, bp); canvas.drawLine(l, bt, l, bt - arm, bp)
                canvas.drawLine(r, bt, r - arm, bt, bp); canvas.drawLine(r, bt, r, bt - arm, bp)
            }
        }
    }

    override fun getOutline(outline: Outline) {
        val b = bounds
        if (b.width() <= 0 || b.height() <= 0) return
        val inset = if (deckled) max(1.5f, tearJitterDp * density).toInt() else 0
        val l = b.left + inset
        val t = b.top + inset
        val r = (b.right - inset).coerceAtLeast(l + 1)
        val bt = (b.bottom - inset).coerceAtLeast(t + 1)
        outline.setRoundRect(l, t, r, bt, if (deckled) 2f * density else cornerRadiusDp * density)
        outline.alpha = (fillAlpha / 255f) * 0.88f
    }

    override fun setAlpha(alpha: Int) {
        opacity = alpha
        fillPaint.alpha = fillAlpha * alpha / 255
        strokePaint.alpha = alpha
        invalidateSelf()
    }

    override fun setColorFilter(colorFilter: ColorFilter?) { fillPaint.colorFilter = colorFilter }

    @Deprecated("Drawable API")
    override fun getOpacity() = PixelFormat.TRANSLUCENT

    private class FastRng(seed: Int) {
        private var state = if (seed == 0) 1 else seed
        fun nextInt(): Int {
            var x = state
            x = x xor (x shl 13); x = x xor (x ushr 17); x = x xor (x shl 5)
            state = x
            return x
        }
        fun nextFloat(): Float = ((nextInt() ushr 8) and 0xffffff) / 16777216f
    }

    companion object {
        const val EDGE_TOP = 1
        const val EDGE_RIGHT = 2
        const val EDGE_BOTTOM = 4
        const val EDGE_LEFT = 8
        const val EDGE_ALL = EDGE_TOP or EDGE_RIGHT or EDGE_BOTTOM or EDGE_LEFT

        private const val TILE_SIZE = 256
        private val shaderLock = Any()
        private val shaderCache = HashMap<Long, BitmapShader>(10)

        fun dark(context: Context) = ModuleAppearance.isDark(context)
        fun body(context: Context) = if (dark(context)) 0xffb59f82.toInt() else 0xff5c432c.toInt()
        fun divider(context: Context) = if (dark(context)) 0xff544232.toInt() else 0xff8c6b46.toInt()
        fun primary(context: Context) = if (dark(context)) 0xffc85c47.toInt() else 0xff9e3326.toInt()
        fun title(context: Context) = if (dark(context)) 0xffeedfc8.toInt() else 0xff2b1d12.toInt()
        fun hint(context: Context) = if (dark(context)) 0xff8f7b62.toInt() else 0xff785b3e.toInt()

        fun tileShader(role: Role, darkMode: Boolean): BitmapShader {
            val key = (role.ordinal.toLong() shl 1) or if (darkMode) 1L else 0L
            synchronized(shaderLock) { shaderCache[key]?.let { return it } }
            val bitmap = synthesizeTile(
                baseRgb = if (darkMode) role.dark else role.light,
                darkMode = darkMode,
                roughness = role.roughness,
                seed = 0x4b524146 xor (role.ordinal * 7919) xor if (darkMode) 0x5a3c else 0x1357
            )
            val shader = BitmapShader(bitmap, Shader.TileMode.REPEAT, Shader.TileMode.REPEAT)
            synchronized(shaderLock) { return shaderCache.getOrPut(key) { shader } }
        }

        private fun synthesizeTile(baseRgb: Int, darkMode: Boolean, roughness: Float, seed: Int): Bitmap {
            val size = TILE_SIZE
            val rng = FastRng(seed)
            val r0 = Color.red(baseRgb).toFloat()
            val g0 = Color.green(baseRgb).toFloat()
            val b0 = Color.blue(baseRgb).toFloat()

            val g1 = 16
            val grid1 = FloatArray(g1 * g1) { rng.nextFloat() * 2f - 1f }
            val g2 = 64
            val grid2 = FloatArray(g2 * g2) { rng.nextFloat() * 2f - 1f }

            fun sampleWrap(grid: FloatArray, gSize: Int, fx: Float, fy: Float): Float {
                val ix = floor(fx).toInt()
                val iy = floor(fy).toInt()
                val x0 = ((ix % gSize) + gSize) % gSize
                val y0 = ((iy % gSize) + gSize) % gSize
                val x1 = (x0 + 1) % gSize
                val y1 = (y0 + 1) % gSize
                val tx = fx - ix
                val ty = fy - iy
                val sx = tx * tx * (3f - 2f * tx)
                val sy = ty * ty * (3f - 2f * ty)
                val a = grid[y0 * gSize + x0]; val b = grid[y0 * gSize + x1]
                val c = grid[y1 * gSize + x0]; val d = grid[y1 * gSize + x1]
                return (a + (b - a) * sx) * (1f - sy) + (c + (d - c) * sx) * sy
            }

            val pixels = IntArray(size * size)
            val amp = (if (darkMode) 14.5f else 22.5f) * roughness
            val inv = 1f / size
            for (y in 0 until size) {
                val fy1 = y * inv * g1
                val fy2 = y * inv * g2
                val lay = sin(y * 0.85f) * 0.12f + sin(y * 0.23f) * 0.08f
                val row = y * size
                for (x in 0 until size) {
                    val n1 = sampleWrap(grid1, g1, x * inv * g1, fy1)
                    val n2 = sampleWrap(grid2, g2, x * inv * g2, fy2)
                    val fine = (rng.nextFloat() * 2f - 1f) * 0.44f
                    val delta = (n1 * 0.44f + n2 * 0.34f + fine * 0.24f + lay) * amp
                    pixels[row + x] = Color.rgb(
                        (r0 + delta * 1.05f).toInt().coerceIn(0, 255),
                        (g0 + delta * 0.96f).toInt().coerceIn(0, 255),
                        (b0 + delta * 0.82f).toInt().coerceIn(0, 255)
                    )
                }
            }

            val bitmap = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888)
            bitmap.setPixels(pixels, 0, size, 0, 0, size, size)
            val canvas = Canvas(bitmap)
            drawSpecks(canvas, rng, size, darkMode, roughness)
            drawFibers(canvas, rng, size, darkMode, roughness)
            return bitmap
        }

        private fun drawSpecks(canvas: Canvas, rng: FastRng, size: Int, darkMode: Boolean, roughness: Float) {
            val paint = Paint(Paint.ANTI_ALIAS_FLAG)
            repeat((360f * roughness).toInt()) {
                val x = rng.nextFloat() * size
                val y = rng.nextFloat() * size
                val w = if (rng.nextFloat() < 0.34f) 2f else 1f
                val h = if (rng.nextFloat() < 0.26f) 2f else 1f
                val isDark = rng.nextFloat() < 0.76f
                paint.color = if (!darkMode) {
                    if (isDark) Color.argb((58 + rng.nextFloat() * 88).toInt(),
                        68 + (rng.nextFloat() * 34).toInt(), 46 + (rng.nextFloat() * 24).toInt(), 24 + (rng.nextFloat() * 18).toInt())
                    else Color.argb((46 + rng.nextFloat() * 56).toInt(), 244, 228, 198)
                } else {
                    if (isDark) Color.argb((74 + rng.nextFloat() * 86).toInt(), 10, 6, 3)
                    else Color.argb((40 + rng.nextFloat() * 58).toInt(), 138, 112, 82)
                }
                canvas.drawRect(x, y, x + w, y + h, paint)
            }
        }

        private fun drawFibers(canvas: Canvas, rng: FastRng, size: Int, darkMode: Boolean, roughness: Float) {
            val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
                style = Paint.Style.STROKE; strokeWidth = 0.9f; strokeCap = Paint.Cap.ROUND
            }
            val path = Path()
            repeat((165f * roughness).toInt()) {
                val x0 = rng.nextFloat() * size
                val y0 = rng.nextFloat() * size
                val len = 5f + rng.nextFloat() * 13f
                val ang = rng.nextFloat() * (Math.PI.toFloat() * 2f)
                val bend = (rng.nextFloat() - 0.5f) * 0.8f
                val xm = x0 + cos(ang) * len * 0.5f + cos(ang + 1.57f) * len * bend * 0.35f
                val ym = y0 + sin(ang) * len * 0.5f + sin(ang + 1.57f) * len * bend * 0.35f
                val x1 = x0 + cos(ang + bend) * len
                val y1 = y0 + sin(ang + bend) * len
                val isDark = rng.nextFloat() < 0.70f
                paint.color = if (!darkMode) {
                    if (isDark) Color.argb((30 + rng.nextFloat() * 52).toInt(), 82, 54, 28)
                    else Color.argb((34 + rng.nextFloat() * 48).toInt(), 245, 229, 196)
                } else {
                    if (isDark) Color.argb((48 + rng.nextFloat() * 64).toInt(), 12, 8, 5)
                    else Color.argb((30 + rng.nextFloat() * 52).toInt(), 134, 108, 78)
                }
                for (ox in -1..1) {
                    val dx = ox * size.toFloat()
                    if (ox != 0 && x0 + dx !in -18f..(size + 18f) && x1 + dx !in -18f..(size + 18f)) continue
                    for (oy in -1..1) {
                        val dy = oy * size.toFloat()
                        if (oy != 0 && y0 + dy !in -18f..(size + 18f) && y1 + dy !in -18f..(size + 18f)) continue
                        path.reset()
                        path.moveTo(x0 + dx, y0 + dy)
                        path.quadTo(xm + dx, ym + dy, x1 + dx, y1 + dy)
                        canvas.drawPath(path, paint)
                    }
                }
            }
        }
    }
}
