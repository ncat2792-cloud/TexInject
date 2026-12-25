package com.vdl.kong520.ui

import android.app.Activity
import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ColorFilter
import android.graphics.Paint
import android.graphics.PixelFormat
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.graphics.drawable.Drawable
import android.os.Handler
import android.os.Looper
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.animation.PathInterpolator
import android.widget.FrameLayout
import android.widget.PopupWindow
import android.widget.TextView
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.feature.FeatureRegistry
import com.vdl.kong520.settings.SettingsStore
import java.text.Collator
import java.util.Locale
import java.util.concurrent.Executors
import java.util.concurrent.ScheduledFuture
import java.util.concurrent.TimeUnit
import kotlin.math.abs

/**
 * Top-right active feature HUD driven by the exact slot state machine from
 * docs/previews/feature_list_preview.html: outer row owns Y shifts, inner tag owns X slides.
 */
internal class FeatureListOverlay(
    private val activity: Activity,
    private val isFpsEnabled: () -> Boolean
) {
    private enum class SlotState { ENTERING, VISIBLE, LEAVING }

    private class Slot(
        val id: String,
        val title: String,
        var widthPx: Float,
        val row: FrameLayout,
        val tag: TextView,
        val background: TagBackground,
        var state: SlotState,
        var pending: Runnable? = null
    )

    private val main = Handler(Looper.getMainLooper())
    private val poller = Executors.newSingleThreadScheduledExecutor()
    private val settings = SettingsStore.open(activity)
    private val collator = Collator.getInstance(Locale.CHINA)
    private val decor = activity.window.decorView
    private var ui: Context = KraftScale.context(activity)
    private val tagTypeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
    private val measurePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = tagTypeface }
    private val enabled = LinkedHashMap<String, String>()
    private val slots = ArrayList<Slot>()
    private var listVisible = settings.featureList
    private var resumed = false
    private var closed = false
    private var pollTask: ScheduledFuture<*>? = null
    private var lastWidth = 0
    private var lastHeight = 0

    private val container = FrameLayout(ui).apply {
        clipChildren = false
        clipToPadding = false
    }

    private val popup = PopupWindow(container, MATCH_PARENT, MATCH_PARENT, false).apply {
        setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
        isTouchable = false
        isFocusable = false
        isOutsideTouchable = false
        isClippingEnabled = false
    }

    private val decorLayoutListener = View.OnLayoutChangeListener { _, l, t, r, b, _, _, _, _ ->
        val w = r - l
        val h = b - t
        if (w <= 0 || h <= 0 || (w == lastWidth && h == lastHeight)) return@OnLayoutChangeListener
        lastWidth = w
        lastHeight = h
        relayout()
    }

    val isListVisible: Boolean get() = listVisible

    init {
        syncMeasurePaint()
        ModuleAppearance.observe(container) { refreshAppearance() }
    }

    fun toggleList() {
        checkMainThread()
        if (closed) return
        listVisible = !listVisible
        settings.setFeatureList(listVisible)
        if (!listVisible) {
            slots.filter { it.state != SlotState.LEAVING }.forEach(::leave)
            return
        }
        val fresh = HashSet<Slot>()
        for ((id, title) in enabled) {
            val existing = slots.find { it.id == id }
            if (existing != null) enter(existing, 0L)
            else fresh += createSlot(id, title).first
        }
        layout(fresh)
        fresh.forEach { enter(it, 0L) }
    }

    fun refresh() {
        checkMainThread()
        if (closed || !resumed) return
        poller.execute(::pollOnce)
    }

    fun resume() {
        checkMainThread()
        if (closed || resumed) return
        resumed = true
        lastWidth = decor.width
        lastHeight = decor.height
        decor.addOnLayoutChangeListener(decorLayoutListener)
        attachPopup()
        pollTask = poller.scheduleWithFixedDelay(::pollOnce, 0L, POLL_INTERVAL_MS, TimeUnit.MILLISECONDS)
    }

    fun pause() {
        checkMainThread()
        if (!resumed) return
        resumed = false
        pollTask?.cancel(false)
        pollTask = null
        decor.removeOnLayoutChangeListener(decorLayoutListener)
        settleAnimations()
        detachPopup()
    }

    fun close() {
        checkMainThread()
        if (closed) return
        closed = true
        resumed = false
        pollTask?.cancel(false)
        pollTask = null
        poller.shutdownNow()
        decor.removeOnLayoutChangeListener(decorLayoutListener)
        clearSlots()
        detachPopup()
    }

    private fun attachPopup() {
        if (popup.isShowing) return
        if (decor.windowToken != null) {
            popup.showAtLocation(decor, Gravity.TOP or Gravity.START, 0, 0)
            return
        }
        decor.post {
            if (!closed && resumed && !popup.isShowing && decor.windowToken != null) {
                popup.showAtLocation(decor, Gravity.TOP or Gravity.START, 0, 0)
            }
        }
    }

    private fun detachPopup() {
        if (popup.isShowing) popup.dismiss()
    }

    private fun pollOnce() {
        val nativeStates = try {
            FeatureRegistry.enabledStates()
        } catch (_: NativeFailure) {
            return
        }
        main.post {
            if (closed || !resumed) return@post
            val snapshot = LinkedHashMap<String, String>()
            for (feature in nativeStates) {
                if (feature.enabled) snapshot[feature.id] = feature.title
            }
            if (isFpsEnabled()) snapshot[FPS_ID] = FPS_TITLE
            applySnapshot(snapshot)
        }
    }

    private fun applySnapshot(next: Map<String, String>) {
        checkMainThread()
        val added = ArrayList<Pair<String, String>>()
        for ((id, title) in next) {
            if (!enabled.containsKey(id)) added += id to title
        }
        val removed = ArrayList<String>()
        for (id in enabled.keys) {
            if (!next.containsKey(id)) removed += id
        }
        if (added.isEmpty() && removed.isEmpty()) return
        for (id in removed) enabled.remove(id)
        for ((id, title) in added) enabled[id] = title
        if (!listVisible) return
        for ((id, title) in added) showFeature(id, title)
        for (id in removed) hideFeature(id)
    }

    private fun showFeature(id: String, title: String) {
        val existing = slots.find { it.id == id }
        if (existing != null) {
            enter(existing, 0L)
            return
        }
        val (slot, index) = createSlot(id, title)
        val rowsBelow = slots.size - 1 - index
        layout(setOf(slot))
        enter(slot, if (rowsBelow > 0) SHIFT_MS else 0L)
    }

    private fun hideFeature(id: String) {
        val slot = slots.find { it.id == id && it.state != SlotState.LEAVING } ?: return
        leave(slot)
    }

    private fun createSlot(id: String, title: String): Pair<Slot, Int> {
        val background = TagBackground(ui)
        val tag = TextView(ui).apply {
            text = title
            typeface = tagTypeface
            gravity = Gravity.CENTER_VERTICAL
            maxLines = 1
            setSingleLine(true)
            includeFontPadding = false
            this.background = background
        }
        styleTag(tag)
        val widthPx = measureWidth(title)
        val row = FrameLayout(ui).apply {
            clipChildren = false
            clipToPadding = false
            addView(tag, FrameLayout.LayoutParams(WRAP_CONTENT, MATCH_PARENT))
        }
        container.addView(row, FrameLayout.LayoutParams(WRAP_CONTENT, dp(TAG_HEIGHT_DU), Gravity.TOP or Gravity.END))
        val slot = Slot(id, title, widthPx, row, tag, background, SlotState.ENTERING)
        moveX(slot, offscreenX(slot), 0L)
        val index = sortedIndex(title, widthPx)
        slots.add(index, slot)
        return slot to index
    }

    // Slide in from the right after delayMs so rows below finish opening the gap first.
    private fun enter(slot: Slot, delayMs: Long) {
        cancelPending(slot)
        slot.state = SlotState.ENTERING
        val startSlide = Runnable {
            moveX(slot, 0f, SLIDE_MS)
            val finish = Runnable {
                slot.pending = null
                slot.state = SlotState.VISIBLE
            }
            slot.pending = finish
            main.postDelayed(finish, SLIDE_MS)
        }
        slot.pending = startSlide
        main.postDelayed(startSlide, delayMs)
    }

    // Slide out right while still holding the slot; release the slot only once fully offscreen.
    private fun leave(slot: Slot) {
        cancelPending(slot)
        slot.state = SlotState.LEAVING
        moveX(slot, offscreenX(slot), SLIDE_MS)
        val removeSlot = Runnable {
            slot.pending = null
            slots.remove(slot)
            container.removeView(slot.row)
            layout()
        }
        slot.pending = removeSlot
        main.postDelayed(removeSlot, SLIDE_MS)
    }

    private fun layout(instant: Set<Slot> = emptySet()) {
        slots.forEachIndexed { index, slot ->
            moveY(slot, rowY(index), if (slot in instant) 0L else SHIFT_MS)
        }
    }

    private fun relayout() {
        checkMainThread()
        ui = KraftScale.context(activity)
        syncMeasurePaint()
        for (slot in slots) {
            slot.background.updateContext(ui)
            styleTag(slot.tag)
            slot.widthPx = measureWidth(slot.title)
            val params = slot.row.layoutParams as FrameLayout.LayoutParams
            params.height = dp(TAG_HEIGHT_DU)
            slot.row.layoutParams = params
        }
        slots.sortWith { a, b ->
            when {
                a.widthPx > b.widthPx + WIDTH_EPSILON_PX -> -1
                b.widthPx > a.widthPx + WIDTH_EPSILON_PX -> 1
                else -> collator.compare(a.title, b.title)
            }
        }
        slots.forEachIndexed { index, slot ->
            moveY(slot, rowY(index), 0L)
            if (slot.state == SlotState.LEAVING) moveX(slot, offscreenX(slot), 0L)
        }
    }

    private fun refreshAppearance() {
        for (slot in slots) {
            slot.tag.setTextColor(KraftKit.ink(ui))
            slot.background.invalidateSelf()
        }
    }

    private fun settleAnimations() {
        val iterator = slots.iterator()
        while (iterator.hasNext()) {
            val slot = iterator.next()
            cancelPending(slot)
            slot.row.animate().cancel()
            slot.tag.animate().cancel()
            if (slot.state == SlotState.LEAVING) {
                container.removeView(slot.row)
                iterator.remove()
            } else {
                slot.state = SlotState.VISIBLE
                slot.tag.translationX = 0f
            }
        }
        slots.forEachIndexed { index, slot -> slot.row.translationY = rowY(index) }
    }

    private fun clearSlots() {
        for (slot in slots) {
            cancelPending(slot)
            slot.row.animate().cancel()
            slot.tag.animate().cancel()
        }
        slots.clear()
        container.removeAllViews()
    }

    private fun cancelPending(slot: Slot) {
        slot.pending?.let(main::removeCallbacks)
        slot.pending = null
    }

    private fun moveY(slot: Slot, y: Float, durationMs: Long) {
        if (durationMs == 0L) {
            slot.row.animate().cancel()
            slot.row.translationY = y
            return
        }
        slot.row.animate().translationY(y).setDuration(durationMs).setInterpolator(EASE).start()
    }

    private fun moveX(slot: Slot, x: Float, durationMs: Long) {
        if (durationMs == 0L) {
            slot.tag.animate().cancel()
            slot.tag.translationX = x
            return
        }
        slot.tag.animate().translationX(x).setDuration(durationMs).setInterpolator(EASE).start()
    }

    private fun sortedIndex(title: String, widthPx: Float): Int {
        for (index in slots.indices) {
            val other = slots[index]
            if (widthPx > other.widthPx + WIDTH_EPSILON_PX) return index
            if (abs(widthPx - other.widthPx) <= WIDTH_EPSILON_PX && collator.compare(title, other.title) < 0) {
                return index
            }
        }
        return slots.size
    }

    private fun styleTag(tag: TextView) {
        tag.setTextSize(TypedValue.COMPLEX_UNIT_PX, spPx(TAG_FONT_SP))
        tag.setTextColor(KraftKit.ink(ui))
        tag.setPadding(dp(TAG_BAR_DU + TAG_PAD_LEFT_DU), 0, dp(TAG_PAD_RIGHT_DU), 0)
    }

    private fun syncMeasurePaint() {
        measurePaint.textSize = spPx(TAG_FONT_SP)
    }

    private fun measureWidth(title: String): Float =
        measurePaint.measureText(title) + dp(TAG_BAR_DU + TAG_PAD_LEFT_DU) + dp(TAG_PAD_RIGHT_DU)

    private fun rowY(index: Int): Float =
        (dp(TAG_TOP_DU) + index * (dp(TAG_HEIGHT_DU) + dp(TAG_GAP_DU))).toFloat()

    private fun offscreenX(slot: Slot): Float = slot.widthPx + dp(OFFSCREEN_EXTRA_DU)
    private fun dp(value: Float): Int = KraftKit.dp(ui, value)
    private fun spPx(sp: Float): Float = sp * ui.resources.displayMetrics.scaledDensity
    private fun checkMainThread() = check(Looper.myLooper() == Looper.getMainLooper())

    private class TagBackground(private var ui: Context) : Drawable() {
        private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
        private val barPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
        private val strokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }

        fun updateContext(next: Context) {
            ui = next
            invalidateSelf()
        }

        override fun draw(canvas: Canvas) {
            val b = bounds
            val w = b.width().toFloat()
            val h = b.height().toFloat()
            val barW = KraftKit.dp(ui, TAG_BAR_DU).toFloat()
            val strokeW = KraftKit.dp(ui, TAG_STROKE_DU).coerceAtLeast(1).toFloat()
            val halfStroke = strokeW * 0.5f

            fillPaint.color = KraftKit.cardColor(ui)
            fillPaint.alpha = if (KraftKit.dark(ui)) TAG_ALPHA_DARK else TAG_ALPHA_LIGHT
            canvas.drawRect(0f, 0f, w, h, fillPaint)

            barPaint.color = KraftKit.vermilion(ui)
            canvas.drawRect(0f, 0f, barW, h, barPaint)

            // Draw top, left, and bottom borders only; the right edge stays flush against the screen.
            strokePaint.color = KraftKit.outline(ui)
            strokePaint.strokeWidth = strokeW
            canvas.drawLine(0f, halfStroke, w, halfStroke, strokePaint)
            canvas.drawLine(halfStroke, 0f, halfStroke, h, strokePaint)
            canvas.drawLine(0f, h - halfStroke, w, h - halfStroke, strokePaint)
        }

        override fun setAlpha(alpha: Int) {
            fillPaint.alpha = alpha
            invalidateSelf()
        }

        override fun setColorFilter(colorFilter: ColorFilter?) {
            fillPaint.colorFilter = colorFilter
            barPaint.colorFilter = colorFilter
            strokePaint.colorFilter = colorFilter
            invalidateSelf()
        }

        @Deprecated("Deprecated in Java")
        override fun getOpacity(): Int = PixelFormat.TRANSLUCENT
    }

    private companion object {
        const val SHIFT_MS = 220L
        const val SLIDE_MS = 280L
        const val POLL_INTERVAL_MS = 250L
        const val TAG_FONT_SP = 10.5f
        const val TAG_HEIGHT_DU = 18f
        const val TAG_GAP_DU = 2f
        const val TAG_PAD_LEFT_DU = 7f
        const val TAG_PAD_RIGHT_DU = 8f
        const val TAG_BAR_DU = 2.5f
        const val TAG_TOP_DU = 6f
        const val TAG_STROKE_DU = 1f
        const val OFFSCREEN_EXTRA_DU = 4f
        const val WIDTH_EPSILON_PX = 0.01f
        const val TAG_ALPHA_DARK = 236
        const val TAG_ALPHA_LIGHT = 242
        const val FPS_ID = "fps"
        const val FPS_TITLE = "帧率显示"
        val EASE = PathInterpolator(0.22f, 0.8f, 0.3f, 1f)
    }
}
