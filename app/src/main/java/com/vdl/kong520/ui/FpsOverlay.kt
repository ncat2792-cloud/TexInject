package com.vdl.kong520.ui

import android.annotation.SuppressLint
import android.app.Activity
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.view.Choreographer
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import android.widget.LinearLayout
import android.widget.PopupWindow
import android.widget.TextView

/** Main-thread owner of one Activity's FPS popup and frame callback. */
internal class FpsOverlay(private val activity: Activity) {
    private var popup: PopupWindow? = null
    private var x = 100
    private var y = 200

    val isShowing: Boolean get() = popup != null

    fun toggle() {
        if (popup != null) close() else show()
    }

    fun close() {
        popup?.dismiss()
    }

    @SuppressLint("ClickableViewAccessibility")
    private fun show() {
        val root = LinearLayout(activity).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(13), dp(9), dp(14), dp(9))
            background = KraftSurface(activity)
            elevation = dp(6).toFloat()
        }
        val label = TextView(activity).apply {
            text = "FPS"
            textSize = 10.5f
            letterSpacing = 0.1f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftSurface.body(activity))
        }
        root.addView(label)
        val divider = View(activity).apply {
            setBackgroundColor(KraftSurface.divider(activity))
        }
        root.addView(divider, LinearLayout.LayoutParams(dp(1), dp(16)).apply {
            leftMargin = dp(9)
            rightMargin = dp(9)
        })
        val value = TextView(activity).apply {
            text = "00"
            textSize = 15f
            typeface = Typeface.MONOSPACE
            paint.isFakeBoldText = true
            setTextColor(KraftSurface.primary(activity))
        }
        root.addView(value)
        ModuleAppearance.observe(root) {
            root.background.invalidateSelf()
            label.setTextColor(KraftSurface.body(activity))
            divider.setBackgroundColor(KraftSurface.divider(activity))
            value.setTextColor(KraftSurface.primary(activity))
        }
        val window = PopupWindow(root, WindowManager.LayoutParams.WRAP_CONTENT,
            WindowManager.LayoutParams.WRAP_CONTENT, false).apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            isClippingEnabled = false
        }
        var touchX = 0
        var touchY = 0
        var originX = 0
        var originY = 0
        root.setOnTouchListener { _, event ->
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    touchX = event.rawX.toInt()
                    touchY = event.rawY.toInt()
                    originX = x
                    originY = y
                }
                MotionEvent.ACTION_MOVE -> {
                    x = originX + event.rawX.toInt() - touchX
                    y = originY + event.rawY.toInt() - touchY
                    window.update(x, y, -1, -1)
                }
            }
            true
        }
        val choreographer = Choreographer.getInstance()
        val counter = FrameCounter()
        val callback = object : Choreographer.FrameCallback {
            override fun doFrame(frameTimeNanos: Long) {
                counter.frame(frameTimeNanos)?.let { value.text = it.toString() }
                choreographer.postFrameCallback(this)
            }
        }
        window.setOnDismissListener {
            choreographer.removeFrameCallback(callback)
            popup = null
        }
        window.showAtLocation(activity.window.decorView, Gravity.TOP or Gravity.START, x, y)
        popup = window
        choreographer.postFrameCallback(callback)
    }

    private fun dp(value: Int) = (value * activity.resources.displayMetrics.density + 0.5f).toInt()
}
