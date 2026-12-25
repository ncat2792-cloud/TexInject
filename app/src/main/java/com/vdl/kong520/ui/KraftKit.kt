package com.vdl.kong520.ui

import android.content.Context
import android.content.res.ColorStateList
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ColorFilter
import android.graphics.DashPathEffect
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.PixelFormat
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.drawable.ClipDrawable
import android.graphics.drawable.Drawable
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.LayerDrawable
import android.graphics.drawable.RippleDrawable
import android.graphics.drawable.StateListDrawable
import android.os.Build
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.Window
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.WindowManager
import android.widget.CheckBox
import android.widget.EditText
import android.widget.HorizontalScrollView
import android.widget.ScrollView
import kotlin.math.max

/** Shared vintage kraft paper palette, gilded rules, stitched leather, ink stamps, and fullscreen policy. */
internal object KraftKit {
    fun dp(context: Context, value: Float): Int = (value * context.resources.displayMetrics.density + 0.5f).toInt()
    fun dp(context: Context, value: Int): Int = dp(context, value.toFloat())

    fun dark(context: Context): Boolean = KraftSurface.dark(context)
    fun ink(context: Context): Int = KraftSurface.title(context)
    fun inkSecondary(context: Context): Int = KraftSurface.body(context)
    fun inkMuted(context: Context): Int = KraftSurface.hint(context)
    fun outline(context: Context): Int = if (dark(context)) 0xff66503d.toInt() else 0xff7a5a3a.toInt()
    fun softOutline(context: Context): Int = if (dark(context)) 0xff4e3d2e.toInt() else 0xff9b7a54.toInt()
    fun slotColor(context: Context): Int = if (dark(context)) KraftSurface.Role.SLOT.dark else KraftSurface.Role.SLOT.light
    fun cardColor(context: Context): Int = if (dark(context)) KraftSurface.Role.CARD.dark else KraftSurface.Role.CARD.light
    fun vermilion(context: Context): Int = KraftSurface.primary(context)
    fun vermilionPressed(context: Context): Int = if (dark(context)) 0xffa94835.toInt() else 0xff7e2419.toInt()
    fun onVermilion(context: Context): Int = if (dark(context)) 0xfffcf5ea.toInt() else 0xfffaf2e4.toInt()
    fun vermilionWash(context: Context): Int = if (dark(context)) 0x33c85c47 else 0x229e3326
    fun mossOn(context: Context): Int = if (dark(context)) 0xff5d8a56.toInt() else 0xff3f5e3b.toInt()
    fun onMoss(): Int = 0xfff7f1e3.toInt()
    fun brass(context: Context): Int = if (dark(context)) 0xffc89b54.toInt() else 0xffa87d38.toInt()

    fun modalSurface(context: Context, seed: Long = 109L): Drawable = KraftSurface(
        context = context, role = KraftSurface.Role.SHEET, deckled = true, fillAlpha = 252, seed = seed,
        strokeColor = outline(context), strokeWidthDp = 1.2f, cornerBracketsColor = ink(context), tearJitterDp = 1.7f
    )

    fun hudSurface(context: Context, outerStroke: Int = outline(context), seed: Long = 211L): Drawable = KraftSurface(
        context = context, role = KraftSurface.Role.HUD, deckled = true,
        fillAlpha = if (dark(context)) 236 else 242, seed = seed,
        strokeColor = outerStroke, strokeWidthDp = 1.1f, tearJitterDp = 1.4f
    )

    fun inputSurface(context: Context): Drawable = StateListDrawable().apply {
        addState(intArrayOf(android.R.attr.state_focused), KraftSurface(
            context, KraftSurface.Role.SLOT, deckled = false, fillAlpha = 255, seed = 521L,
            cornerRadiusDp = 2f, strokeColor = vermilion(context), strokeWidthDp = 1.5f, innerDashedColor = softOutline(context)
        ))
        addState(intArrayOf(), KraftSurface(
            context, KraftSurface.Role.SLOT, deckled = false, fillAlpha = 255, seed = 521L,
            cornerRadiusDp = 2f, strokeColor = outline(context), strokeWidthDp = 1f, innerDashedColor = softOutline(context)
        ))
    }

    fun noteCard(context: Context, seed: Long = 419L): Drawable = KraftSurface(
        context, KraftSurface.Role.CARD, deckled = false, fillAlpha = 252, seed = seed,
        cornerRadiusDp = 2f, strokeColor = softOutline(context), strokeWidthDp = 0.8f, innerDashedColor = vermilion(context)
    )

    fun giltRule(context: Context): View = View(context).apply {
        val mid = brass(context)
        val edge = mid and 0x00ffffff
        background = GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, intArrayOf(edge, mid, edge))
    }

    fun primaryButton(context: Context, color: Int = vermilion(context), endColor: Int? = null, radiusDp: Float = 2f): Drawable {
        if (endColor != null) {
            return GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, intArrayOf(color, endColor)).apply {
                cornerRadius = dp(context, radiusDp).toFloat()
                setStroke(dp(context, 1.1f).coerceAtLeast(1), ink(context))
            }
        }
        val normal = KraftStampBoxDrawable(context, color, ink(context), 0x55fff0d8, radiusDp)
        val pressed = KraftStampBoxDrawable(context, if (color == vermilion(context)) vermilionPressed(context) else color,
            ink(context), 0x44fff0d8, radiusDp)
        val states = StateListDrawable().apply {
            addState(intArrayOf(android.R.attr.state_pressed), pressed)
            addState(intArrayOf(android.R.attr.state_focused), pressed)
            addState(intArrayOf(), normal)
        }
        return RippleDrawable(ColorStateList.valueOf(0x2efff5e4), states, null)
    }

    fun secondaryButton(context: Context, radiusDp: Float = 2f): Drawable {
        val normal = KraftSurface(context, KraftSurface.Role.CARD, deckled = false, fillAlpha = 255, seed = 613L,
            cornerRadiusDp = radiusDp, strokeColor = ink(context), strokeWidthDp = 1.1f)
        val pressed = KraftSurface(context, KraftSurface.Role.DEEP, deckled = false, fillAlpha = 255, seed = 617L,
            cornerRadiusDp = radiusDp, strokeColor = ink(context), strokeWidthDp = 1.1f)
        val states = StateListDrawable().apply {
            addState(intArrayOf(android.R.attr.state_pressed), pressed)
            addState(intArrayOf(android.R.attr.state_focused), pressed)
            addState(intArrayOf(), normal)
        }
        val ripple = if (dark(context)) 0x26eedfc8 else 0x1e2b1d12
        return RippleDrawable(ColorStateList.valueOf(ripple), states, null)
    }

    fun stampBox(context: Context, fillColor: Int, borderColor: Int, innerFrameColor: Int? = null, radiusDp: Float = 2f): Drawable =
        KraftStampBoxDrawable(context, fillColor, borderColor, innerFrameColor, radiusDp)

    fun stampButton(context: Context, enabled: Boolean): Drawable = if (enabled) {
        KraftStampBoxDrawable(context, mossOn(context), ink(context), 0x45fff8e6, radiusDp = 2f)
    } else {
        KraftStampBoxDrawable(context, if (dark(context)) 0x22000000 else 0x10000000, outline(context), null, radiusDp = 2f)
    }

    fun openStamp(context: Context): Drawable =
        KraftStampBoxDrawable(context, vermilionWash(context), vermilion(context), null, radiusDp = 2f)

    fun badgeStamp(context: Context): Drawable =
        KraftStampBoxDrawable(context, vermilionWash(context), vermilion(context), null, radiusDp = 1.5f)

    fun waxSeal(context: Context): Drawable = WaxSealDrawable(context, dark(context))

    fun sealBadge(context: Context): Drawable = waxSeal(context)

    fun brassRulerTrack(context: Context): Drawable = BrassRulerTrackDrawable(context, dark(context))

    fun brassThumb(context: Context): Drawable = BrassThumbDrawable(context, dark(context))

    fun compassDisc(context: Context): Drawable = KraftDiscDrawable(context)

    fun leatherCover(context: Context): Drawable = LeatherCoverDrawable(context, dark(context))

    fun stitchedSpine(context: Context): View = StitchedSpineView(context)

    fun gutterShadow(context: Context, shadowOnRight: Boolean): View = GutterShadowView(context, shadowOnRight)

    fun indexTab(context: Context, selected: Boolean, seed: Long): Drawable = KraftSurface(
        context = context,
        role = if (selected) KraftSurface.Role.CARD else KraftSurface.Role.DEEP,
        deckled = true,
        fillAlpha = 255,
        seed = seed,
        strokeColor = if (selected) ink(context) else outline(context),
        strokeWidthDp = if (selected) 1.2f else 0.9f,
        tearJitterDp = 1.4f,
        tearEdgesMask = KraftSurface.EDGE_TOP or KraftSurface.EDGE_RIGHT or KraftSurface.EDGE_BOTTOM
    )

    fun tabStampFrame(context: Context): Drawable =
        KraftStampBoxDrawable(context, Color.TRANSPARENT, vermilion(context), null, radiusDp = 1.5f)

    /** Replaces the platform tick glyph with the ledger tick box; [accent] colours the checked state. */
    fun styleCheckBox(box: CheckBox, accent: Int = vermilion(box.context)) {
        box.buttonTintList = null
        box.buttonDrawable = KraftCheckDrawable(box.context, accent)
        box.setPadding(dp(box.context, 6), box.paddingTop, box.paddingRight, box.paddingBottom)
    }

    /** Horizontal ProgressBar drawable: recessed slot track with a vermilion stamp fill clipped by level. */
    fun progressTrack(context: Context): Drawable {
        val track = KraftSurface(context, KraftSurface.Role.SLOT, deckled = false, fillAlpha = 255, seed = 547L,
            cornerRadiusDp = 1.5f, strokeColor = softOutline(context), strokeWidthDp = 0.8f)
        val stamp = KraftStampBoxDrawable(context, vermilion(context), vermilionPressed(context), null, radiusDp = 1.5f)
        val fill = ClipDrawable(stamp, Gravity.START, ClipDrawable.HORIZONTAL)
        return LayerDrawable(arrayOf(track, fill)).apply {
            setId(0, android.R.id.background)
            setId(1, android.R.id.progress)
        }
    }

    /** Slot input surface plus vermilion caret, selection wash and ink-drop selection handles. */
    fun styleInput(field: EditText) {
        val context = field.context
        field.background = inputSurface(context)
        field.highlightColor = vermilionWash(context)
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) return
        field.textCursorDrawable = GradientDrawable().apply {
            setColor(vermilion(context))
            setSize(dp(context, 2), dp(context, 18))
        }
        field.setTextSelectHandle(KraftHandleDrawable(context, KraftHandleDrawable.Kind.INSERTION))
        field.setTextSelectHandleLeft(KraftHandleDrawable(context, KraftHandleDrawable.Kind.START))
        field.setTextSelectHandleRight(KraftHandleDrawable(context, KraftHandleDrawable.Kind.END))
    }

    fun scrollView(context: Context): ScrollView = ScrollView(context).apply { styleScrollbars(this) }

    fun horizontalScrollView(context: Context): HorizontalScrollView =
        HorizontalScrollView(context).apply { styleScrollbars(this) }

    private fun styleScrollbars(view: View) {
        val context = view.context
        view.overScrollMode = View.OVER_SCROLL_NEVER
        view.scrollBarSize = dp(context, 3)
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) return
        view.verticalScrollbarThumbDrawable = scrollThumb(context)
        view.horizontalScrollbarThumbDrawable = scrollThumb(context)
    }

    private fun scrollThumb(context: Context): Drawable = GradientDrawable().apply {
        setColor(brass(context))
        cornerRadius = dp(context, 1.5f).toFloat()
    }

    fun bindPressFeedback(view: View) {
        view.setOnTouchListener { target, event ->
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN -> target.animate().scaleX(0.985f).scaleY(0.985f).setDuration(75L).start()
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL ->
                    target.animate().scaleX(1f).scaleY(1f).setDuration(110L).start()
            }
            false
        }
    }

    @Suppress("DEPRECATION")
    fun applyFullscreenWindow(window: Window) {
        window.attributes = window.attributes.apply {
            layoutInDisplayCutoutMode = if (Build.VERSION.SDK_INT >= 30)
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
            else WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
        }
        if (Build.VERSION.SDK_INT >= 30) {
            window.setDecorFitsSystemWindows(false)
            window.decorView.windowInsetsController?.apply {
                systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
                hide(WindowInsets.Type.systemBars())
            }
        } else {
            window.decorView.systemUiVisibility = View.SYSTEM_UI_FLAG_LAYOUT_STABLE or
                View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN or View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION or
                View.SYSTEM_UI_FLAG_FULLSCREEN or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
        }
    }

    fun parseColorOrNull(raw: String): Int? {
        val value = raw.trim()
        if (value.isEmpty()) return null
        return try { Color.parseColor(value) } catch (_: IllegalArgumentException) { null }
    }

    private class LeatherCoverDrawable(context: Context, private val darkMode: Boolean) : Drawable() {
        private val density = context.resources.displayMetrics.density
        private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val borderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = max(1.5f, 1.5f * density)
            color = if (darkMode) 0xff4a3525.toInt() else 0xff6b482e.toInt()
        }
        private val stitchPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = max(1f, density)
            color = if (darkMode) 0x55967452 else 0x55d4ae7a
            pathEffect = DashPathEffect(floatArrayOf(5f * density, 4f * density), 0f)
        }
        private val rect = RectF()

        override fun onBoundsChange(bounds: Rect) {
            super.onBoundsChange(bounds)
            val c0 = if (darkMode) 0xff21160f.toInt() else 0xff452b1b.toInt()
            val c1 = if (darkMode) 0xff130c08.toInt() else 0xff24140b.toInt()
            fillPaint.shader = LinearGradient(bounds.left.toFloat(), bounds.top.toFloat(),
                bounds.right.toFloat(), bounds.bottom.toFloat(), c0, c1, Shader.TileMode.CLAMP)
        }

        override fun draw(canvas: Canvas) {
            val b = bounds
            if (b.width() <= 0 || b.height() <= 0) return
            val radius = 7f * density
            rect.set(b.left.toFloat(), b.top.toFloat(), b.right.toFloat(), b.bottom.toFloat())
            canvas.drawRoundRect(rect, radius, radius, fillPaint)
            rect.inset(0.75f * density, 0.75f * density)
            canvas.drawRoundRect(rect, radius, radius, borderPaint)
            val inset = 3.5f * density
            rect.set(b.left + inset, b.top + inset, b.right - inset, b.bottom - inset)
            canvas.drawRoundRect(rect, radius * 0.6f, radius * 0.6f, stitchPaint)
        }

        override fun setAlpha(alpha: Int) { fillPaint.alpha = alpha; invalidateSelf() }
        override fun setColorFilter(colorFilter: ColorFilter?) { fillPaint.colorFilter = colorFilter }
        @Deprecated("Drawable API") override fun getOpacity(): Int = PixelFormat.TRANSLUCENT
    }

    private class StitchedSpineView(context: Context) : View(context) {
        private val density = context.resources.displayMetrics.density
        private val bgPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val threadPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeCap = Paint.Cap.ROUND
            strokeWidth = max(1.4f, 1.5f * density)
            color = 0x99e4c592.toInt()
        }

        override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
            super.onSizeChanged(w, h, oldw, oldh)
            bgPaint.shader = LinearGradient(
                0f, 0f, w.toFloat(), 0f,
                intArrayOf(0x66180c05, 0xcc2c190d.toInt(), 0x66180c05),
                floatArrayOf(0f, 0.5f, 1f), Shader.TileMode.CLAMP
            )
        }

        override fun onDraw(canvas: Canvas) {
            canvas.drawRect(0f, 0f, width.toFloat(), height.toFloat(), bgPaint)
            val cx = width * 0.5f
            val dash = 8f * density
            val gap = 7f * density
            var y = 10f * density
            val maxY = height - 10f * density
            while (y < maxY) {
                canvas.drawLine(cx, y, cx, kotlin.math.min(y + dash, maxY), threadPaint)
                y += dash + gap
            }
        }
    }

    private class GutterShadowView(context: Context, private val shadowOnRight: Boolean) : View(context) {
        private val paint = Paint()
        private var cachedWidth = -1
        private var cachedDark: Boolean? = null
        override fun onDraw(canvas: Canvas) {
            if (width <= 0 || height <= 0) return
            val isDark = dark(context)
            val band = dp(context, 14).toFloat().coerceAtMost(width * 0.25f)
            val x0 = if (shadowOnRight) width - band else 0f
            val x1 = if (shadowOnRight) width.toFloat() else band
            if (cachedWidth != width || cachedDark != isDark) {
                cachedWidth = width
                cachedDark = isDark
                val tint = if (isDark) 0x55000000 else 0x2a3a2210
                paint.shader = LinearGradient(x0, 0f, x1, 0f,
                    if (shadowOnRight) Color.TRANSPARENT else tint,
                    if (shadowOnRight) tint else Color.TRANSPARENT, Shader.TileMode.CLAMP)
            }
            canvas.drawRect(x0, 0f, x1, height.toFloat(), paint)
        }
    }
}
