package com.vdl.kong520.ui

import android.annotation.SuppressLint
import android.app.Activity
import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.os.Build
import android.view.Gravity
import android.view.HapticFeedbackConstants
import android.view.MotionEvent
import android.view.View
import android.view.ViewConfiguration
import android.view.WindowManager
import android.widget.LinearLayout
import android.widget.PopupWindow
import android.widget.TextView
import kotlin.math.abs

/** Draggable hand-torn kraft floating quick-toggle chips pinned from the console ledger. */
internal class KraftFloatingChips(private val activity: Activity) {
    private val ui: Context = KraftScale.context(activity)
    private data class Chip(
        val key: String,
        val title: String,
        val toggleable: Boolean,
        val popup: PopupWindow,
        val root: LinearLayout,
        val label: TextView,
        var x: Int,
        var y: Int,
        var enabled: Boolean
    )

    private val chips = LinkedHashMap<String, Chip>()

    fun isPinned(key: String): Boolean = chips.containsKey(key)

    fun togglePin(
        key: String,
        title: String,
        toggleable: Boolean,
        enabled: Boolean,
        onTrigger: () -> Unit
    ): Boolean {
        val existing = chips.remove(key)
        if (existing != null) {
            dismissPopup(existing.popup)
            return false
        }
        showChip(key, title, toggleable, enabled, onTrigger)
        return true
    }

    fun updateState(key: String, enabled: Boolean) {
        val chip = chips[key] ?: return
        chip.enabled = enabled
        applyStyle(chip)
    }

    fun close() {
        val list = chips.values.toList()
        chips.clear()
        list.forEach { dismissPopup(it.popup) }
    }

    private fun showChip(
        key: String,
        title: String,
        toggleable: Boolean,
        enabled: Boolean,
        onTrigger: () -> Unit
    ) {
        val d = KraftKit.dp(ui, 1)
        val label = TextView(ui).apply {
            text = title
            textSize = 12f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setSingleLine(true)
        }
        val root = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            minimumWidth = d * 68
            minimumHeight = d * 38
            setPadding(d * 12, d * 7, d * 12, d * 7)
            elevation = d * 4f
            isClickable = true
            isFocusable = true
            addView(label)
        }
        val popup = PopupWindow(root, WindowManager.LayoutParams.WRAP_CONTENT, WindowManager.LayoutParams.WRAP_CONTENT, false).apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            isClippingEnabled = false
        }
        val stagger = d * 36 * (chips.size % 6)
        val chip = Chip(key, title, toggleable, popup, root, label, d * 24 + stagger, d * 196 + stagger, enabled)
        applyStyle(chip)
        ModuleAppearance.observe(root) { applyStyle(chip) }
        chips[key] = chip
        popup.setOnDismissListener { if (chips[key]?.popup === popup) chips.remove(key) }
        bindTouch(chip, onTrigger)
        try {
            popup.showAtLocation(activity.window.decorView, Gravity.TOP or Gravity.START, chip.x, chip.y)
        } catch (_: WindowManager.BadTokenException) {
            chips.remove(key)
        }
    }

    private fun applyStyle(chip: Chip) {
        val active = chip.toggleable && chip.enabled
        val stroke = if (active) KraftKit.mossOn(ui) else KraftKit.outline(ui)
        chip.root.background = KraftKit.hudSurface(ui, outerStroke = stroke, seed = 211L + chip.key.hashCode())
        chip.label.setTextColor(if (active) KraftKit.mossOn(ui) else KraftKit.ink(ui))
        val state = if (!chip.toggleable) "快捷操作" else if (active) "已开启" else "已关闭"
        chip.root.contentDescription = "${chip.title}，$state。点击执行，长按后拖动。"
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            chip.root.stateDescription = state
        }
    }

    @SuppressLint("ClickableViewAccessibility")
    private fun bindTouch(chip: Chip, onTrigger: () -> Unit) {
        val slop = ViewConfiguration.get(ui).scaledTouchSlop
        chip.root.setOnClickListener { onTrigger() }
        var downX = 0f
        var downY = 0f
        var startX = 0
        var startY = 0
        var dragging = false
        var moved = false
        val startDrag = Runnable {
            if (chip.popup.isShowing && !moved) {
                dragging = true
                chip.root.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS)
                chip.root.animate().scaleX(1.06f).scaleY(1.06f).setDuration(80L).start()
            }
        }
        chip.root.setOnTouchListener { view, event ->
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    downX = event.rawX; downY = event.rawY
                    startX = chip.x; startY = chip.y
                    dragging = false; moved = false
                    view.postDelayed(startDrag, 320L)
                }
                MotionEvent.ACTION_MOVE -> {
                    val dx = event.rawX - downX
                    val dy = event.rawY - downY
                    if (!dragging) {
                        if (abs(dx) > slop || abs(dy) > slop) {
                            moved = true
                            view.removeCallbacks(startDrag)
                        }
                    } else {
                        val decor = activity.window.decorView
                        chip.x = (startX + dx.toInt()).coerceIn(0, (decor.width - view.width).coerceAtLeast(0))
                        chip.y = (startY + dy.toInt()).coerceIn(0, (decor.height - view.height).coerceAtLeast(0))
                        if (chip.popup.isShowing) chip.popup.update(chip.x, chip.y, -1, -1)
                    }
                }
                MotionEvent.ACTION_UP -> {
                    view.removeCallbacks(startDrag)
                    if (dragging) view.animate().scaleX(1f).scaleY(1f).setDuration(90L).start()
                    else if (!moved) view.performClick()
                    dragging = false
                }
                MotionEvent.ACTION_CANCEL -> {
                    view.removeCallbacks(startDrag)
                    if (dragging) view.animate().scaleX(1f).scaleY(1f).setDuration(90L).start()
                    dragging = false
                }
            }
            true
        }
    }

    private fun dismissPopup(popup: PopupWindow) {
        if (!popup.isShowing) return
        try { popup.dismiss() }
        catch (_: IllegalArgumentException) {}
    }
}
