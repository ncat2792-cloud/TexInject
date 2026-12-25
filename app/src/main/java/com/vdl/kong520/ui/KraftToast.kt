package com.vdl.kong520.ui

import android.animation.ObjectAnimator
import android.app.Activity
import android.graphics.PixelFormat
import android.graphics.Typeface
import android.os.Handler
import android.os.Looper
import android.text.TextUtils
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.WindowManager
import android.widget.EditText
import android.widget.TextView

/**
 * Kraft note-slip notice replacing the system Toast. The slip is an untouchable, unfocusable
 * application window added last on the activity token, so it stacks above module dialogs.
 */
internal object KraftToast {
    const val SHORT_MS = 2000L
    const val LONG_MS = 3500L
    private const val FADE_MS = 160L
    private const val SHAKE_MS = 260L
    private const val BOTTOM_OFFSET_DP = 64
    private const val MAX_LINES = 6
    private const val MAX_WIDTH_FRACTION = 0.82f
    private const val SLIP_SEED = 233L

    private data class Notice(val activity: Activity, val message: String, val durationMs: Long)

    private val main = Handler(Looper.getMainLooper())
    private val queue = ArrayDeque<Notice>()
    private var showing = false

    fun show(activity: Activity, message: String, durationMs: Long = SHORT_MS) {
        check(Looper.myLooper() == Looper.getMainLooper())
        queue.addLast(Notice(activity, message, durationMs))
        if (!showing) showNext()
    }

    /** Rejects a field value with a shake and a kraft notice instead of the system error bubble. */
    fun rejectInput(activity: Activity, field: EditText, message: String) {
        field.requestFocus()
        val shift = KraftKit.dp(activity, 6).toFloat()
        val smallShift = shift * 0.6f
        ObjectAnimator.ofFloat(field, View.TRANSLATION_X, 0f, -shift, shift, -smallShift, smallShift, 0f)
            .setDuration(SHAKE_MS)
            .start()
        show(activity, message)
    }

    private fun showNext() {
        while (queue.isNotEmpty()) {
            val notice = queue.removeFirst()
            if (notice.activity.isFinishing || notice.activity.isDestroyed) continue
            present(notice)
            return
        }
        showing = false
    }

    private fun present(notice: Notice) {
        val activity = notice.activity
        val slip = slip(activity, notice.message)
        val flags = WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or
            WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE or
            WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
        val params = WindowManager.LayoutParams(
            WRAP_CONTENT, WRAP_CONTENT, WindowManager.LayoutParams.TYPE_APPLICATION, flags, PixelFormat.TRANSLUCENT
        ).apply {
            gravity = Gravity.BOTTOM or Gravity.CENTER_HORIZONTAL
            y = KraftKit.dp(activity, BOTTOM_OFFSET_DP)
            layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
            title = "KraftToast"
        }
        showing = true
        activity.windowManager.addView(slip, params)
        slip.alpha = 0f
        slip.animate().alpha(1f).setDuration(FADE_MS).start()
        main.postDelayed({ dismiss(activity, slip) }, notice.durationMs)
    }

    private fun dismiss(activity: Activity, slip: View) {
        slip.animate().alpha(0f).setDuration(FADE_MS).withEndAction {
            // The activity may have been destroyed meanwhile; its windows are then already removed.
            if (slip.isAttachedToWindow) activity.windowManager.removeViewImmediate(slip)
            showNext()
        }.start()
    }

    private fun slip(activity: Activity, message: String): TextView = TextView(activity).apply {
        val padH = KraftKit.dp(activity, 16)
        val padV = KraftKit.dp(activity, 10)
        text = message
        textSize = 13f
        gravity = Gravity.CENTER
        maxLines = MAX_LINES
        ellipsize = TextUtils.TruncateAt.END
        maxWidth = (activity.resources.displayMetrics.widthPixels * MAX_WIDTH_FRACTION).toInt()
        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        setTextColor(KraftKit.ink(activity))
        setLineSpacing(KraftKit.dp(activity, 2).toFloat(), 1f)
        background = KraftKit.hudSurface(activity, seed = SLIP_SEED)
        setPadding(padH, padV, padH, padV)
    }
}
