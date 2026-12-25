package com.vdl.kong520.ui

import android.app.Activity
import android.graphics.Color
import android.graphics.drawable.ColorDrawable
import android.os.Handler
import android.os.Looper
import android.view.ViewGroup
import android.widget.LinearLayout
import android.widget.PopupWindow
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.feature.FeatureRegistry
import org.json.JSONObject
import java.util.concurrent.Executors

internal abstract class HudOverlay(
    protected val activity: Activity,
    private val feature: String,
    private val interval: Long,
    private val fadeMillis: Long,
    width: Int,
    private val message: (String) -> Unit
) {
    private val main = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadExecutor()
    protected val card = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
    private val popup = PopupWindow(card, dp(width), ViewGroup.LayoutParams.WRAP_CONTENT, false).apply {
        setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
        isTouchable = false
    }
    private val poll = Runnable { refresh() }
    private var resumed = false
    private var generation = 0L
    private var hiding = false
    private val fade = Runnable {
        onHidden()
        card.animate().alpha(0f).setDuration(fadeMillis).withEndAction { popup.dismiss() }.start()
    }

    protected abstract fun show(window: PopupWindow)
    // Prepare images on this HUD's worker. Only the returned binding runs on the UI thread.
    protected abstract fun frame(target: JSONObject): (() -> Unit)?
    protected open fun onHidden() = Unit
    protected fun dp(value: Int) = (value * activity.resources.displayMetrics.density + .5f).toInt()

    fun resume() {
        resumed = true
        refresh()
    }

    fun pause() {
        resumed = false
        generation++
        main.removeCallbacks(poll)
        dismiss()
    }

    fun close() {
        pause()
        worker.shutdownNow()
    }

    fun toggle() = query(toggle = true)

    fun refresh() {
        if (resumed) query(toggle = false)
    }

    private fun query(toggle: Boolean) {
        main.removeCallbacks(poll)
        val current = ++generation
        worker.execute {
            try {
                if (toggle) FeatureRegistry.toggle(feature)
                val target = FeatureRegistry.query(feature, "hud")
                val ok = target.getBoolean("ok")
                val disabled = !ok && target.getString("error") == "feature_disabled"
                val bind = if (ok) frame(target) else null
                main.post { if (resumed && current == generation) render(disabled, bind) }
            } catch (error: NativeFailure) {
                main.post { if (resumed && current == generation) failed(error) }
            }
        }
    }

    private fun failed(error: NativeFailure) {
        dismiss()
        message(error.message!!)
    }

    private fun dismiss() {
        main.removeCallbacks(fade)
        card.animate().cancel()
        hiding = false
        onHidden()
        popup.dismiss()
    }

    private fun render(disabled: Boolean, bind: (() -> Unit)?) {
        if (disabled) {
            dismiss()
            return
        }
        main.postDelayed(poll, interval)
        if (bind == null) {
            if (popup.isShowing && !hiding) {
                hiding = true
                main.postDelayed(fade, 1000)
            }
            return
        }
        main.removeCallbacks(fade)
        card.animate().cancel()
        hiding = false
        card.alpha = 1f
        bind()
        if (!popup.isShowing) show(popup)
    }
}
