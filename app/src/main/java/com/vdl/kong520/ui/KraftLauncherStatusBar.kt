package com.vdl.kong520.ui

import android.animation.ValueAnimator
import android.content.Context
import android.graphics.Canvas
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.Typeface
import android.view.View
import android.view.animation.LinearInterpolator
import kotlin.math.max
import kotlin.math.min

/** Recessed coarse-kraft header status track with brass ruler ticks and tabular rate badge. */
internal class KraftLauncherStatusBar(context: Context) : View(context) {
    enum class Tone { IDLE, MODULE, HOST, ERROR }

    private var label = "启动台就绪 · 等待操作"
    private var trailing = "冷启动直载"
    private var percent: Int? = null
    private var indeterminate = false
    private var tone = Tone.IDLE
    private var sweepPhase = 0f

    private val bgPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val groovePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val borderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val tickPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
    }
    private val badgeBgPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val badgeBorderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val badgeTextPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        typeface = Typeface.create(Typeface.MONOSPACE, Typeface.BOLD)
    }
    private val rect = RectF()
    private val fillRect = RectF()
    private val badgeRect = RectF()

    private val animator = ValueAnimator.ofFloat(0f, 1f).apply {
        duration = 1650L
        repeatCount = ValueAnimator.INFINITE
        interpolator = LinearInterpolator()
        addUpdateListener {
            sweepPhase = it.animatedValue as Float
            invalidate()
        }
    }

    init {
        ModuleAppearance.observe(this) { invalidate() }
    }

    fun update(label: String, trailing: String, percent: Int?, indeterminate: Boolean, tone: Tone) {
        val clamped = percent?.coerceIn(0, 100)
        if (this.label == label && this.trailing == trailing && this.percent == clamped &&
            this.indeterminate == indeterminate && this.tone == tone) return
        this.label = label
        this.trailing = trailing
        this.percent = clamped
        this.indeterminate = indeterminate
        this.tone = tone
        syncAnimation()
        invalidate()
    }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        syncAnimation()
    }

    override fun onDetachedFromWindow() {
        animator.cancel()
        super.onDetachedFromWindow()
    }

    private fun syncAnimation() {
        val shouldRun = isAttachedToWindow && indeterminate
        if (shouldRun && !animator.isStarted) animator.start()
        else if (!shouldRun && animator.isStarted) animator.cancel()
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val w = width.toFloat()
        val h = height.toFloat()
        if (w <= 4f || h <= 4f) return
        val dark = KraftKit.dark(context)
        val density = resources.displayMetrics.density
        val radius = min(h * 0.28f, 6f * density)
        val stroke = max(1f, 1.1f * density)
        rect.set(stroke, stroke, w - stroke, h - stroke)

        bgPaint.color = KraftKit.slotColor(context)
        canvas.drawRoundRect(rect, radius, radius, bgPaint)
        groovePaint.color = if (dark) 0x55000000 else 0x2a3b2410
        groovePaint.strokeWidth = stroke
        canvas.drawLine(rect.left + radius, rect.top + stroke, rect.right - radius, rect.top + stroke, groovePaint)

        val innerLeft = rect.left + stroke
        val innerTop = rect.top + stroke
        val innerRight = rect.right - stroke
        val innerBottom = rect.bottom - stroke
        val innerWidth = max(0f, innerRight - innerLeft)
        drawFill(canvas, dark, innerLeft, innerTop, innerRight, innerBottom, innerWidth, radius)
        drawTicks(canvas, dark, innerLeft, innerRight, innerBottom, h, density)

        borderPaint.color = if (tone == Tone.ERROR) KraftKit.vermilion(context) else KraftKit.outline(context)
        borderPaint.strokeWidth = stroke
        canvas.drawRoundRect(rect, radius, radius, borderPaint)

        val padH = max(8f, h * 0.30f)
        val textSz = (h * 0.36f).coerceIn(10f * density, 14.5f * density)
        textPaint.textSize = textSz
        badgeTextPaint.textSize = textSz * 0.88f
        val textRight = drawTrailingBadge(canvas, dark, innerLeft, innerRight, h, padH, density)
        val filledEnough = !indeterminate && (percent ?: 0) >= 48 && tone != Tone.IDLE
        textPaint.color = if (filledEnough) KraftKit.onVermilion(context) else KraftKit.ink(context)
        val drawn = ellipsize(label, textPaint, max(24f, textRight - (innerLeft + padH)))
        val fm = textPaint.fontMetrics
        canvas.drawText(drawn, innerLeft + padH, h * 0.5f - (fm.ascent + fm.descent) * 0.5f, textPaint)
    }

    private fun drawFill(canvas: Canvas, dark: Boolean, left: Float, top: Float, right: Float, bottom: Float, width: Float, radius: Float) {
        if (indeterminate && width > 8f) {
            val bandW = width * 0.34f
            val x0 = left - bandW + sweepPhase * (width + bandW)
            val cl0 = max(left, x0)
            val cl1 = min(right, x0 + bandW)
            if (cl1 <= cl0) return
            val base = if (tone == Tone.HOST) KraftKit.vermilion(context) else KraftKit.brass(context)
            val mid = (base and 0x00ffffff) or 0x7a000000
            val edge = base and 0x00ffffff
            fillPaint.shader = LinearGradient(x0, 0f, x0 + bandW, 0f, intArrayOf(edge, mid, edge), null, Shader.TileMode.CLAMP)
            fillRect.set(cl0, top, cl1, bottom)
            canvas.drawRoundRect(fillRect, radius * 0.7f, radius * 0.7f, fillPaint)
            fillPaint.shader = null
            return
        }
        val pct = percent ?: return
        if (pct <= 0 || width <= 4f || tone == Tone.IDLE) return
        val (start, end) = when (tone) {
            Tone.MODULE -> if (dark) 0x995d8a56.toInt() to 0xcc75a56c.toInt() else 0xaa466a3e.toInt() to 0xcc5b8252.toInt()
            Tone.HOST -> if (dark) 0x99c85c47.toInt() to 0xcce27c66.toInt() else 0xaa9e3326.toInt() to 0xccbd4636.toInt()
            Tone.ERROR -> 0xaa8e241c.toInt() to 0xccb5362a.toInt()
            Tone.IDLE -> 0 to 0
        }
        fillRect.set(left, top, left + width * (pct / 100f), bottom)
        fillPaint.shader = LinearGradient(fillRect.left, fillRect.top, fillRect.right, fillRect.bottom, start, end, Shader.TileMode.CLAMP)
        canvas.drawRoundRect(fillRect, radius * 0.75f, radius * 0.75f, fillPaint)
        fillPaint.shader = null
    }

    private fun drawTicks(canvas: Canvas, dark: Boolean, left: Float, right: Float, bottom: Float, h: Float, density: Float) {
        tickPaint.color = if (dark) 0x58c89b54 else 0x5e7a5a3a
        tickPaint.strokeWidth = max(1f, 0.9f * density)
        val step = max(8f, 12f * density)
        var x = left + step
        var idx = 1
        while (x < right - step * 0.5f) {
            val tickH = if (idx % 5 == 0) h * 0.22f else h * 0.12f
            canvas.drawLine(x, bottom - tickH, x, bottom, tickPaint)
            x += step
            idx++
        }
    }

    private fun drawTrailingBadge(canvas: Canvas, dark: Boolean, left: Float, right: Float, h: Float, padH: Float, density: Float): Float {
        if (trailing.isEmpty()) return right - padH
        val badgePadX = max(6f, h * 0.22f)
        val badgeH = h * 0.64f
        val badgeW = badgeTextPaint.measureText(trailing) + badgePadX * 2f
        val bRight = right - max(4f, h * 0.16f)
        val bLeft = max(left + h * 0.6f, bRight - badgeW)
        val bTop = (h - badgeH) * 0.5f
        badgeRect.set(bLeft, bTop, bRight, bTop + badgeH)
        badgeBgPaint.color = if (dark) 0xcc1e1610.toInt() else 0xd8e8d2aa.toInt()
        badgeBorderPaint.color = KraftKit.softOutline(context)
        badgeBorderPaint.strokeWidth = max(1f, 0.85f * density)
        val bRad = badgeH * 0.28f
        canvas.drawRoundRect(badgeRect, bRad, bRad, badgeBgPaint)
        canvas.drawRoundRect(badgeRect, bRad, bRad, badgeBorderPaint)
        badgeTextPaint.color = when (tone) {
            Tone.ERROR, Tone.HOST -> KraftKit.vermilion(context)
            Tone.MODULE -> KraftKit.mossOn(context)
            Tone.IDLE -> KraftKit.inkSecondary(context)
        }
        val fm = badgeTextPaint.fontMetrics
        canvas.drawText(trailing, badgeRect.left + badgePadX, badgeRect.centerY() - (fm.ascent + fm.descent) * 0.5f, badgeTextPaint)
        return bLeft - padH * 0.7f
    }

    private fun ellipsize(source: String, paint: Paint, maxWidth: Float): String {
        if (paint.measureText(source) <= maxWidth) return source
        val ellipsis = "…"
        val ellW = paint.measureText(ellipsis)
        if (maxWidth <= ellW) return ellipsis
        var end = source.length
        while (end > 1 && paint.measureText(source, 0, end) + ellW > maxWidth) end--
        return source.substring(0, end) + ellipsis
    }
}
