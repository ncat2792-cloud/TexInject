package com.vdl.kong520.ui

import android.annotation.SuppressLint
import android.app.Activity
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.view.Gravity
import android.view.MotionEvent
import android.view.ViewConfiguration
import android.widget.PopupWindow
import android.widget.TextView
import kotlin.math.hypot

@SuppressLint("ClickableViewAccessibility")
internal class Watermark(private val activity: Activity, text: String, onClick: () -> Unit) {
    private val content = TextView(activity).apply {
        this.text = text
        textSize = 12.5f
        gravity = Gravity.CENTER
        maxWidth = dp(240)
        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        setTextColor(KraftSurface.title(activity))
        setPadding(dp(14), dp(8), dp(14), dp(8))
        background = KraftSurface(activity)
        elevation = dp(6).toFloat()
        contentDescription = "点击打开面板，按住拖动位置"
        setOnClickListener { onClick() }
    }
    private val popup = PopupWindow(content, -2, -2, false).apply {
        setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
        isOutsideTouchable = false
        isClippingEnabled = true
    }

    init {
        ModuleAppearance.observe(content) {
            content.setTextColor(KraftSurface.title(activity))
            content.background.invalidateSelf()
        }
        var downX = 0f
        var downY = 0f
        var previousX = 0f
        var previousY = 0f
        var offsetX = 0f
        var offsetY = 0f
        var dragging = false
        val slop = ViewConfiguration.get(activity).scaledTouchSlop
        content.setOnTouchListener { _, motion ->
            when (motion.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    downX = motion.rawX
                    downY = motion.rawY
                    previousX = downX
                    previousY = downY
                    dragging = false
                    content.animate().scaleX(0.96f).scaleY(0.96f).setDuration(75).start()
                }
                MotionEvent.ACTION_MOVE -> {
                    if (hypot(motion.rawX - downX, motion.rawY - downY) > slop) dragging = true
                    if (dragging) {
                        offsetX -= motion.rawX - previousX
                        offsetY -= motion.rawY - previousY
                        popup.update(offsetX.toInt(), offsetY.toInt(), -1, -1)
                    }
                    previousX = motion.rawX
                    previousY = motion.rawY
                }
                MotionEvent.ACTION_UP -> {
                    content.animate().scaleX(1f).scaleY(1f).setDuration(110).start()
                    if (!dragging && motion.eventTime - motion.downTime < ViewConfiguration.getLongPressTimeout()) content.performClick()
                }
                MotionEvent.ACTION_CANCEL -> content.animate().scaleX(1f).scaleY(1f).setDuration(110).start()
            }
            true
        }
        @SuppressLint("DiscouragedApi", "InternalInsetResource")
        val navigationBar = activity.resources.getIdentifier("navigation_bar_height", "dimen", "android")
        val offset = if (navigationBar == 0) 0 else activity.resources.getDimensionPixelSize(navigationBar)
        popup.showAtLocation(activity.window.decorView, Gravity.BOTTOM or Gravity.END, 0, -offset)
    }

    fun close() { popup.dismiss() }
    private fun dp(value: Int) = (value * activity.resources.displayMetrics.density + 0.5f).toInt()
}
