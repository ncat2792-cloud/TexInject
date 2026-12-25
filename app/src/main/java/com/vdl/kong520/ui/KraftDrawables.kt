package com.vdl.kong520.ui

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ColorFilter
import android.graphics.LinearGradient
import android.graphics.Outline
import android.graphics.Paint
import android.graphics.Path
import android.graphics.PixelFormat
import android.graphics.RadialGradient
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.drawable.Drawable
import kotlin.math.max
import kotlin.math.min

/** Embossed crimson wax seal badge matching legacy KraftPaperTheme.WaxSealDrawable. */
internal class WaxSealDrawable(context: Context, private val darkSnapshot: Boolean = KraftKit.dark(context)) : Drawable() {
    private val density = context.resources.displayMetrics.density
    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val rimPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = max(1f, 1.2f * density)
        color = if (darkSnapshot) 0xff5a1d14.toInt() else 0xff5a160e.toInt()
    }
    private val innerRingPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = max(1f, 0.9f * density)
        color = 0x52ffe4cc
    }

    override fun onBoundsChange(bounds: Rect) {
        super.onBoundsChange(bounds)
        val cx = bounds.exactCenterX()
        val cy = bounds.exactCenterY()
        val r = (min(bounds.width(), bounds.height()) * 0.5f).coerceAtLeast(1f)
        val hi = if (darkSnapshot) 0xffe27c66.toInt() else 0xffd45642.toInt()
        val mid = if (darkSnapshot) 0xffc85c47.toInt() else 0xff9e3326.toInt()
        val lo = if (darkSnapshot) 0xff6b2418.toInt() else 0xff5d1810.toInt()
        fillPaint.shader = RadialGradient(
            cx - r * 0.25f, cy - r * 0.25f, r * 1.25f,
            intArrayOf(hi, mid, lo), floatArrayOf(0f, 0.52f, 1f), Shader.TileMode.CLAMP
        )
    }

    override fun draw(canvas: Canvas) {
        val r = min(bounds.width(), bounds.height()) * 0.5f - density
        if (r <= 1f) return
        val cx = bounds.exactCenterX()
        val cy = bounds.exactCenterY()
        canvas.drawCircle(cx, cy, r, fillPaint)
        canvas.drawCircle(cx, cy, r, rimPaint)
        canvas.drawCircle(cx, cy, r * 0.76f, innerRingPaint)
    }

    override fun setAlpha(alpha: Int) { fillPaint.alpha = alpha; invalidateSelf() }
    override fun setColorFilter(colorFilter: ColorFilter?) { fillPaint.colorFilter = colorFilter; invalidateSelf() }
    @Deprecated("Drawable API") override fun getOpacity(): Int = PixelFormat.TRANSLUCENT
}

/** Engraved ruler track with 20 tick marks for ledger workbench SeekBars. */
internal class BrassRulerTrackDrawable(
    context: Context,
    private val darkSnapshot: Boolean = KraftKit.dark(context)
) : Drawable() {
    private val density = context.resources.displayMetrics.density
    private val baseLinePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = if (darkSnapshot) 0xffeedfc8.toInt() else 0xff2b1d12.toInt()
        strokeWidth = max(1.5f, 1.8f * density)
        strokeCap = Paint.Cap.SQUARE
    }
    private val tickPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = if (darkSnapshot) 0xaa9a8268.toInt() else 0xaa5a4028.toInt()
        strokeWidth = max(1f, density)
    }
    private val activePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = if (darkSnapshot) 0xffc85c47.toInt() else 0xff9e3326.toInt()
        strokeWidth = max(2.2f, 2.5f * density)
        strokeCap = Paint.Cap.SQUARE
    }

    override fun onLevelChange(level: Int): Boolean {
        invalidateSelf()
        return true
    }

    override fun draw(canvas: Canvas) {
        val b = bounds
        if (b.width() <= 0 || b.height() <= 0) return
        val y = b.exactCenterY() + 3f * density
        val left = b.left.toFloat()
        val right = b.right.toFloat()
        val span = right - left
        canvas.drawLine(left, y, right, y, baseLinePaint)
        val tickCount = 20
        for (i in 0..tickCount) {
            val x = left + span * (i.toFloat() / tickCount)
            val h = if (i % 5 == 0) 8f * density else 4.5f * density
            canvas.drawLine(x, y - h, x, y, tickPaint)
        }
        val progressX = left + span * (level / 10000f).coerceIn(0f, 1f)
        canvas.drawLine(left, y, progressX, y, activePaint)
    }

    override fun setAlpha(alpha: Int) { baseLinePaint.alpha = alpha; activePaint.alpha = alpha }
    override fun setColorFilter(colorFilter: ColorFilter?) {
        baseLinePaint.colorFilter = colorFilter
        activePaint.colorFilter = colorFilter
    }
    @Deprecated("Drawable API") override fun getOpacity(): Int = PixelFormat.TRANSLUCENT
}

/** Brushed antique brass rectangular slider thumb matching legacy BrassThumbDrawable. */
internal class BrassThumbDrawable(
    context: Context,
    private val darkSnapshot: Boolean = KraftKit.dark(context)
) : Drawable() {
    private val density = context.resources.displayMetrics.density
    private val wPx = (14f * density).toInt().coerceAtLeast(10)
    private val hPx = (22f * density).toInt().coerceAtLeast(16)
    private val bodyPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val borderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = max(1.2f, 1.3f * density)
        color = if (darkSnapshot) 0xff523916.toInt() else 0xff5f4319.toInt()
    }
    private val gleamPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        strokeWidth = max(1.5f, 1.6f * density)
        color = if (darkSnapshot) 0xbbf4db9e.toInt() else 0xbbf6de9e.toInt()
        strokeCap = Paint.Cap.ROUND
    }
    private val rect = RectF()

    override fun getIntrinsicWidth(): Int = wPx
    override fun getIntrinsicHeight(): Int = hPx

    override fun onBoundsChange(bounds: Rect) {
        super.onBoundsChange(bounds)
        val hi = if (darkSnapshot) 0xfff0d498.toInt() else 0xffe9cb86.toInt()
        val mid = if (darkSnapshot) 0xffc89b54.toInt() else 0xffa87d38.toInt()
        val lo = if (darkSnapshot) 0xff5a3f18.toInt() else 0xff6b4b1c.toInt()
        bodyPaint.shader = LinearGradient(
            bounds.left.toFloat(), bounds.top.toFloat(), bounds.right.toFloat(), bounds.bottom.toFloat(),
            intArrayOf(hi, mid, lo), floatArrayOf(0f, 0.55f, 1f), Shader.TileMode.CLAMP
        )
    }

    override fun draw(canvas: Canvas) {
        val b = bounds
        if (b.width() <= 0 || b.height() <= 0) return
        rect.set(b.left + 1f, b.top + 1f, b.right - 1f, b.bottom - 1f)
        val rad = 3.5f * density
        canvas.drawRoundRect(rect, rad, rad, bodyPaint)
        canvas.drawRoundRect(rect, rad, rad, borderPaint)
        val gx = rect.left + rect.width() * 0.34f
        canvas.drawLine(gx, rect.top + 3f * density, gx, rect.bottom - 3f * density, gleamPaint)
    }

    override fun setAlpha(alpha: Int) { bodyPaint.alpha = alpha }
    override fun setColorFilter(colorFilter: ColorFilter?) { bodyPaint.colorFilter = colorFilter }
    @Deprecated("Drawable API") override fun getOpacity(): Int = PixelFormat.TRANSLUCENT
}

/** Circular fibrous kraft compass disc matching legacy KraftDiscDrawable. */
internal class KraftDiscDrawable(
    context: Context,
    private val role: KraftSurface.Role = KraftSurface.Role.HUD,
    private val strokeColor: Int = KraftKit.outline(context),
    private val guideColor: Int = KraftKit.softOutline(context),
    private val fillAlpha: Int = if (KraftKit.dark(context)) 215 else 210,
    private val showCrosshair: Boolean = true
) : Drawable() {
    private val density = context.resources.displayMetrics.density
    private val darkAtCreate = KraftKit.dark(context)
    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.FILL
        shader = KraftSurface.tileShader(role, darkAtCreate)
        alpha = fillAlpha
    }
    private val strokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = max(1.2f, 1.4f * density)
        color = strokeColor
    }
    private val guidePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = max(0.8f, 0.9f * density)
        color = guideColor
        alpha = 150
    }

    override fun draw(canvas: Canvas) {
        val b = bounds
        val w = b.width().toFloat()
        val h = b.height().toFloat()
        if (w <= 0f || h <= 0f) return
        val cx = b.exactCenterX()
        val cy = b.exactCenterY()
        val radius = (min(w, h) * 0.5f) - strokePaint.strokeWidth * 0.5f
        if (radius <= 1f) return
        canvas.drawCircle(cx, cy, radius, fillPaint)
        if (showCrosshair) {
            canvas.drawCircle(cx, cy, radius * 0.62f, guidePaint)
            val tick = radius * 0.16f
            val inset = 4f * density
            canvas.drawLine(cx - radius + inset, cy, cx - radius + inset + tick, cy, guidePaint)
            canvas.drawLine(cx + radius - inset - tick, cy, cx + radius - inset, cy, guidePaint)
            canvas.drawLine(cx, cy - radius + inset, cx, cy - radius + inset + tick, guidePaint)
            canvas.drawLine(cx, cy + radius - inset - tick, cx, cy + radius - inset, guidePaint)
        }
        canvas.drawCircle(cx, cy, radius, strokePaint)
    }

    override fun setAlpha(alpha: Int) { fillPaint.alpha = (fillAlpha * alpha) / 255; strokePaint.alpha = alpha; invalidateSelf() }
    override fun setColorFilter(colorFilter: ColorFilter?) { fillPaint.colorFilter = colorFilter; strokePaint.colorFilter = colorFilter; invalidateSelf() }
    override fun getOutline(outline: Outline) {
        val b = bounds
        if (b.width() <= 0 || b.height() <= 0) return
        outline.setOval(b)
        outline.alpha = (fillAlpha / 255f) * 0.88f
    }
    @Deprecated("Drawable API") override fun getOpacity(): Int = PixelFormat.TRANSLUCENT
}

/** Crisp vintage rectangular ink-stamp box for toggles, badges, and buttons. */
internal class KraftStampBoxDrawable(
    context: Context,
    private val fillColor: Int,
    borderColor: Int,
    innerFrameColor: Int? = null,
    private val radiusDp: Float = 2f
) : Drawable() {
    private val density = context.resources.displayMetrics.density
    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL; color = fillColor }
    private val borderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE; strokeWidth = max(1.2f, 1.4f * density); color = borderColor
    }
    private val innerPaint = innerFrameColor?.let { col ->
        Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeWidth = max(0.8f, 0.9f * density); color = col }
    }
    private val rect = RectF()

    override fun draw(canvas: Canvas) {
        val b = bounds
        if (b.width() <= 0 || b.height() <= 0) return
        val pad = borderPaint.strokeWidth * 0.5f
        rect.set(b.left + pad, b.top + pad, b.right - pad, b.bottom - pad)
        val rad = radiusDp * density
        if (Color.alpha(fillColor) > 0) canvas.drawRoundRect(rect, rad, rad, fillPaint)
        canvas.drawRoundRect(rect, rad, rad, borderPaint)
        innerPaint?.let { ip ->
            val inset = 2.6f * density
            if (rect.width() > inset * 2.5f && rect.height() > inset * 2.5f) {
                rect.inset(inset, inset)
                canvas.drawRoundRect(rect, (rad - 1f).coerceAtLeast(0f), (rad - 1f).coerceAtLeast(0f), ip)
            }
        }
    }

    override fun setAlpha(alpha: Int) { fillPaint.alpha = (Color.alpha(fillColor) * alpha) / 255; borderPaint.alpha = alpha; invalidateSelf() }
    override fun setColorFilter(colorFilter: ColorFilter?) { fillPaint.colorFilter = colorFilter; borderPaint.colorFilter = colorFilter; invalidateSelf() }
    @Deprecated("Drawable API") override fun getOpacity(): Int = PixelFormat.TRANSLUCENT
}

/** Ledger tick box for CompoundButtons: recessed slot square, inked tick when state_checked. */
internal class KraftCheckDrawable(private val context: Context, private val accent: Int) : Drawable() {
    private val density = context.resources.displayMetrics.density
    private val sizePx = (20f * density).toInt()
    private val boxPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
    private val borderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = max(1.2f, 1.3f * density)
    }
    private val tickPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = max(1.8f, 2.2f * density)
        strokeCap = Paint.Cap.ROUND
        strokeJoin = Paint.Join.ROUND
        color = accent
    }
    private val rect = RectF()
    private val tick = Path()
    private var checked = false
    private var enabled = true
    private var opacity = 255

    override fun getIntrinsicWidth(): Int = sizePx
    override fun getIntrinsicHeight(): Int = sizePx
    override fun isStateful(): Boolean = true

    override fun onStateChange(state: IntArray): Boolean {
        val nextChecked = state.contains(android.R.attr.state_checked)
        val nextEnabled = state.contains(android.R.attr.state_enabled)
        if (nextChecked == checked && nextEnabled == enabled) return false
        checked = nextChecked
        enabled = nextEnabled
        invalidateSelf()
        return true
    }

    override fun draw(canvas: Canvas) {
        val b = bounds
        if (b.width() <= 0 || b.height() <= 0) return
        val inset = 2f * density
        rect.set(b.left + inset, b.top + inset, b.right - inset, b.bottom - inset)
        val alpha = if (enabled) opacity else opacity * DISABLED_ALPHA / 255
        val accentWash = (accent and 0x00ffffff) or ACCENT_WASH_ALPHA
        boxPaint.color = if (checked) accentWash else KraftKit.slotColor(context)
        boxPaint.alpha = Color.alpha(boxPaint.color) * alpha / 255
        borderPaint.color = if (checked) accent else KraftKit.outline(context)
        borderPaint.alpha = alpha
        val radius = 2f * density
        canvas.drawRoundRect(rect, radius, radius, boxPaint)
        canvas.drawRoundRect(rect, radius, radius, borderPaint)
        if (!checked) return
        val w = rect.width()
        val h = rect.height()
        tick.reset()
        tick.moveTo(rect.left + w * 0.22f, rect.top + h * 0.52f)
        tick.lineTo(rect.left + w * 0.42f, rect.top + h * 0.72f)
        tick.lineTo(rect.left + w * 0.80f, rect.top + h * 0.30f)
        tickPaint.alpha = alpha
        canvas.drawPath(tick, tickPaint)
    }

    override fun setAlpha(alpha: Int) { opacity = alpha; invalidateSelf() }
    override fun setColorFilter(colorFilter: ColorFilter?) {
        boxPaint.colorFilter = colorFilter
        borderPaint.colorFilter = colorFilter
        tickPaint.colorFilter = colorFilter
        invalidateSelf()
    }
    @Deprecated("Drawable API") override fun getOpacity(): Int = PixelFormat.TRANSLUCENT

    private companion object {
        const val DISABLED_ALPHA = 110
        const val ACCENT_WASH_ALPHA = 0x33000000
    }
}

/**
 * Vermilion ink-drop text selection handle. The tip sits on the Editor hotspot:
 * 3/4 of the width for the start handle, 1/4 for the end handle, 1/2 for the insertion handle.
 */
internal class KraftHandleDrawable(context: Context, private val kind: Kind) : Drawable() {
    enum class Kind { START, END, INSERTION }

    private val density = context.resources.displayMetrics.density
    private val sizePx = (22f * density).toInt()
    private val radius = 8f * density
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.FILL
        color = KraftKit.vermilion(context)
    }
    private val shape = Path()
    private val circle = Path()
    private val corner = Path()

    override fun getIntrinsicWidth(): Int = sizePx
    override fun getIntrinsicHeight(): Int = sizePx

    override fun onBoundsChange(bounds: Rect) {
        super.onBoundsChange(bounds)
        circle.reset()
        corner.reset()
        val top = bounds.top.toFloat()
        val width = bounds.width().toFloat()
        when (kind) {
            Kind.START -> {
                val tipX = bounds.left + width * 0.75f
                circle.addCircle(tipX - radius, top + radius, radius, Path.Direction.CW)
                corner.addRect(tipX - radius, top, tipX, top + radius, Path.Direction.CW)
            }
            Kind.END -> {
                val tipX = bounds.left + width * 0.25f
                circle.addCircle(tipX + radius, top + radius, radius, Path.Direction.CW)
                corner.addRect(tipX, top, tipX + radius, top + radius, Path.Direction.CW)
            }
            Kind.INSERTION -> {
                val tipX = bounds.left + width * 0.5f
                val diagonal = radius * SQRT_HALF
                val centerY = top + radius * SQRT_TWO
                circle.addCircle(tipX, centerY, radius, Path.Direction.CW)
                corner.moveTo(tipX, top)
                corner.lineTo(tipX + diagonal, centerY - diagonal)
                corner.lineTo(tipX, centerY)
                corner.lineTo(tipX - diagonal, centerY - diagonal)
                corner.close()
            }
        }
        shape.op(circle, corner, Path.Op.UNION)
    }

    override fun draw(canvas: Canvas) {
        canvas.drawPath(shape, paint)
    }

    override fun setAlpha(alpha: Int) { paint.alpha = alpha; invalidateSelf() }
    override fun setColorFilter(colorFilter: ColorFilter?) { paint.colorFilter = colorFilter; invalidateSelf() }
    @Deprecated("Drawable API") override fun getOpacity(): Int = PixelFormat.TRANSLUCENT

    private companion object {
        const val SQRT_TWO = 1.4142135f
        const val SQRT_HALF = 0.70710677f
    }
}
