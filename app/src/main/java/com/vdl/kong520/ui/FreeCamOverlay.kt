package com.vdl.kong520.ui

import android.annotation.SuppressLint
import android.app.Activity
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.graphics.drawable.GradientDrawable
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.PopupWindow
import android.widget.TextView
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.feature.FeatureRegistry
import org.json.JSONObject
import java.util.concurrent.Executors
import kotlin.math.max
import kotlin.math.sqrt

/** Floating touch joystick and altitude controls shown while FreeCam is active. */
internal class FreeCamOverlay(
    private val activity: Activity,
    private val message: (String) -> Unit
) {
    private val main = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadExecutor()
    private val lock = Any()
    private val axes = FloatArray(3) // [forward, right, up]
    private var joyPopup: PopupWindow? = null
    private var btnPopup: PopupWindow? = null
    private var resumed = false
    private var active = false
    private var closed = false
    private var lastSent = FloatArray(3)
    private var sentOnce = false

    private val loop = object : Runnable {
        override fun run() {
            if (!active || !resumed || closed) return
            val forward: Float
            val right: Float
            val up: Float
            synchronized(lock) {
                forward = axes[0]
                right = axes[1]
                up = axes[2]
            }
            val moving = forward != 0f || right != 0f || up != 0f
            val changed = !sentOnce || forward != lastSent[0] || right != lastSent[1] || up != lastSent[2]
            if (moving || changed) {
                lastSent[0] = forward; lastSent[1] = right; lastSent[2] = up
                sentOnce = true
                worker.execute {
                    try {
                        val payload = JSONObject()
                            .put("forward", forward.toDouble())
                            .put("right", right.toDouble())
                            .put("up", up.toDouble())
                        val res = FeatureRegistry.action("freeCam", "setInput", payload)
                        if (!res.optBoolean("enabled", false)) {
                            main.post { hideViews(); active = false }
                        }
                    } catch (_: NativeFailure) {
                        main.post { hideViews(); active = false }
                    }
                }
            }
            main.postDelayed(this, 50L)
        }
    }

    fun toggle() {
        if (closed) return
        worker.execute {
            try {
                val state = FeatureRegistry.toggle("freeCam")
                val enabled = state.optBoolean("enabled", false)
                main.post {
                    if (closed) return@post
                    active = enabled
                    if (enabled && resumed) showViews() else hideViews()
                }
            } catch (error: NativeFailure) {
                main.post { message(error.message ?: "自由视角切换失败") }
            }
        }
    }

    fun refresh() {
        if (closed || !resumed) return
        worker.execute {
            try {
                val enabled = FeatureRegistry.query("freeCam").optBoolean("enabled", false)
                main.post {
                    if (closed) return@post
                    active = enabled
                    if (enabled && resumed) showViews() else hideViews()
                }
            } catch (_: NativeFailure) {}
        }
    }

    fun resume() {
        resumed = true
        refresh()
    }

    fun pause() {
        resumed = false
        hideViews()
    }

    fun close() {
        closed = true
        resumed = false
        active = false
        hideViews()
        worker.shutdownNow()
    }

    private fun showViews() {
        if (joyPopup?.isShowing == true && btnPopup?.isShowing == true) return
        hideViews()
        val d = activity.resources.displayMetrics.density
        val joySize = (112 * d).toInt()
        val btnW = (52 * d).toInt()
        val btnH = (52 * d).toInt()
        val marginX = (18 * d).toInt()
        val marginY = (28 * d).toInt()

        val joystick = createJoystick(d, joySize)
        val joyWin = PopupWindow(joystick, joySize, joySize, false).apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            isClippingEnabled = false
        }

        val btnPanel = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
            addView(createDirButton("▲", 1.2f, d, btnW, btnH, 907))
            addView(createDirButton("▼", -1.2f, d, btnW, btnH, 911))
        }
        val panelH = btnH * 2 + (8 * d).toInt()
        val btnWin = PopupWindow(btnPanel, btnW, panelH, false).apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            isClippingEnabled = false
        }

        val decor = activity.window.decorView
        try {
            joyWin.showAtLocation(decor, Gravity.BOTTOM or Gravity.START, marginX, marginY)
            btnWin.showAtLocation(decor, Gravity.BOTTOM or Gravity.END, marginX, marginY)
        } catch (_: WindowManager.BadTokenException) {
            dismissSafe(joyWin)
            dismissSafe(btnWin)
            return
        }
        joyPopup = joyWin
        btnPopup = btnWin
        sentOnce = false
        main.removeCallbacks(loop)
        main.post(loop)
    }

    private fun hideViews() {
        main.removeCallbacks(loop)
        synchronized(lock) { axes[0] = 0f; axes[1] = 0f; axes[2] = 0f }
        sentOnce = false
        joyPopup?.let(::dismissSafe)
        btnPopup?.let(::dismissSafe)
        joyPopup = null
        btnPopup = null
    }

    @SuppressLint("ClickableViewAccessibility")
    private fun createJoystick(d: Float, size: Int): View {
        val innerSize = (42 * d).toInt()
        val maxDist = (size - innerSize) / 2f
        val outer = FrameLayout(activity).apply { elevation = 7f * d }
        val thumbBg = GradientDrawable().apply { shape = GradientDrawable.OVAL }
        val inner = View(activity).apply {
            background = thumbBg
            elevation = 2f * d
        }
        outer.addView(inner, FrameLayout.LayoutParams(innerSize, innerSize, Gravity.CENTER))

        fun style() {
            outer.background = KraftKit.compassDisc(activity)
            val fill = if (outer.isPressed) KraftKit.vermilionPressed(activity) else KraftKit.vermilion(activity)
            thumbBg.setColor(fill)
            thumbBg.setStroke(max(1, (1.2f * d).toInt()), KraftKit.ink(activity))
        }
        style()
        ModuleAppearance.observe(outer) { style() }

        outer.setOnTouchListener { _, event ->
            val released = event.actionMasked == MotionEvent.ACTION_UP ||
                event.actionMasked == MotionEvent.ACTION_CANCEL
            outer.isPressed = !released
            var dx = event.x - size / 2f
            var dy = event.y - size / 2f
            var dist = sqrt((dx * dx + dy * dy).toDouble()).toFloat()
            if (dist < 0.001f) dist = 0.001f
            if (dist > maxDist) {
                dx = dx / dist * maxDist
                dy = dy / dist * maxDist
                dist = maxDist
            }
            if (released) {
                style()
                inner.animate().translationX(0f).translationY(0f).scaleX(1f).scaleY(1f).setDuration(120L).start()
                synchronized(lock) { axes[0] = 0f; axes[1] = 0f }
            } else {
                if (event.actionMasked == MotionEvent.ACTION_DOWN) {
                    style()
                    inner.animate().scaleX(0.92f).scaleY(0.92f).setDuration(80L).start()
                }
                inner.translationX = dx
                inner.translationY = dy
                val ratio = dist / maxDist
                val dead = 0.1f
                if (ratio > dead) {
                    val speed = (ratio - dead) / (1f - dead)
                    synchronized(lock) {
                        axes[0] = (-dy / maxDist) * speed
                        axes[1] = (dx / maxDist) * speed
                    }
                } else {
                    synchronized(lock) { axes[0] = 0f; axes[1] = 0f }
                }
            }
            true
        }
        return outer
    }

    @SuppressLint("ClickableViewAccessibility")
    private fun createDirButton(label: String, upValue: Float, d: Float, w: Int, h: Int, seed: Long): TextView {
        val btn = TextView(activity).apply {
            text = label
            textSize = 16f
            gravity = Gravity.CENTER
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            elevation = 5f * d
            layoutParams = LinearLayout.LayoutParams(w, h).apply {
                setMargins(0, (2 * d).toInt(), 0, (2 * d).toInt())
            }
        }
        fun style() {
            btn.background = if (btn.isPressed) KraftKit.primaryButton(activity)
            else KraftKit.hudSurface(activity, outerStroke = KraftKit.outline(activity), seed = seed)
            btn.setTextColor(if (btn.isPressed) KraftKit.onVermilion(activity) else KraftKit.ink(activity))
        }
        style()
        ModuleAppearance.observe(btn) { style() }
        btn.setOnTouchListener { _, event ->
            val released = event.actionMasked == MotionEvent.ACTION_UP ||
                event.actionMasked == MotionEvent.ACTION_CANCEL
            btn.isPressed = !released
            if (event.actionMasked == MotionEvent.ACTION_DOWN) {
                style()
                btn.animate().scaleX(0.94f).scaleY(0.94f).setDuration(80L).start()
                synchronized(lock) { axes[2] = upValue }
            } else if (released) {
                style()
                btn.animate().scaleX(1f).scaleY(1f).setDuration(100L).start()
                synchronized(lock) { axes[2] = 0f }
            }
            true
        }
        return btn
    }

    private fun dismissSafe(popup: PopupWindow) {
        if (!popup.isShowing) return
        try { popup.dismiss() }
        catch (_: IllegalArgumentException) {}
    }
}
