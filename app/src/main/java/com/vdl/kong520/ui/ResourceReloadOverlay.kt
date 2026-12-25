package com.vdl.kong520.ui

import android.app.Activity
import android.app.Dialog
import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.view.Gravity
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.Window
import android.view.WindowManager
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView

/** Full-screen Kraft overlay displaying resource pack hot-reload progress and failure details. */
internal class ResourceReloadOverlay(private val activity: Activity, private val ui: Context) {
    private var dialog: Dialog? = null
    private var statusBar: KraftLauncherStatusBar? = null
    private var statusLabel: TextView? = null
    private var actionButton: TextView? = null
    private var cancelAction: (() -> Unit)? = null

    fun show(onCancel: () -> Unit) {
        dismiss()
        cancelAction = onCancel
        val dp = { v: Int -> KraftKit.dp(ui, v) }
        val overlay = Dialog(activity, android.R.style.Theme_DeviceDefault_NoActionBar_Fullscreen).apply {
            requestWindowFeature(Window.FEATURE_NO_TITLE)
            setCancelable(false)
            setCanceledOnTouchOutside(false)
        }
        val surface = FrameLayout(ui).apply {
            background = KraftSurface(ui, KraftSurface.Role.DEEP, deckled = false, fillAlpha = 250, seed = 919L)
            isClickable = true
        }
        val card = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            setPadding(dp(24), dp(20), dp(24), dp(18))
            background = KraftKit.modalSurface(ui, seed = 929L)
        }
        card.addView(TextView(ui).apply {
            text = "资源包热重载"
            textSize = 19f
            typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
            setTextColor(KraftKit.ink(ui))
        })
        card.addView(KraftKit.giltRule(ui), LinearLayout.LayoutParams(MATCH_PARENT, dp(1).coerceAtLeast(1)).apply {
            topMargin = dp(8)
            bottomMargin = dp(12)
        })
        val bar = KraftLauncherStatusBar(ui)
        statusBar = bar
        card.addView(bar, LinearLayout.LayoutParams(MATCH_PARENT, dp(32)))
        val detail = TextView(ui).apply {
            text = "正在等待游戏资源任务…"
            textSize = 12.5f
            gravity = Gravity.CENTER
            setTextColor(KraftKit.inkSecondary(ui))
            setPadding(0, dp(10), 0, dp(12))
        }
        statusLabel = detail
        card.addView(detail, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        val button = KraftDialog.button(ui, "取消", primary = false) {
            cancelAction?.invoke()
            detail.text = "正在等待原生任务结束…"
        }
        actionButton = button
        card.addView(button, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
        val cardWidth = minOf(dp(400), (ui.resources.displayMetrics.widthPixels * 0.88f).toInt())
        surface.addView(card, FrameLayout.LayoutParams(cardWidth, WRAP_CONTENT, Gravity.CENTER))
        overlay.setContentView(surface)
        try {
            overlay.show()
        } catch (_: WindowManager.BadTokenException) {
            return
        }
        overlay.window?.apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            setLayout(MATCH_PARENT, MATCH_PARENT)
            KraftKit.applyFullscreenWindow(this)
        }
        dialog = overlay
    }

    fun update(state: String, phases: Int, atlases: Int, finishCompleted: Boolean, reason: String) {
        val phaseCount = Integer.bitCount(phases and 0b1111)
        val atlasCount = Integer.bitCount(atlases and 0b11)
        val percent = when (state) {
            "pending_game_update" -> 8
            "publishing_resource_stack" -> 20
            "reloading_resources", "waiting_native_completion" -> {
                val base = 20 + phaseCount * 14 + atlasCount * 10
                if (finishCompleted) maxOf(base, 96) else minOf(base, 94)
            }
            "finished" -> 100
            else -> 0
        }
        val text = when (state) {
            "pending_game_update" -> "正在等待游戏资源任务"
            "publishing_resource_stack" -> "正在应用资源包顺序"
            "reloading_resources" -> "正在重建材质与贴图"
            "waiting_native_completion" -> "正在等待原生任务结束 $reason"
            "finished" -> "资源包重载完成"
            else -> "正在处理资源包…"
        }
        statusBar?.update(text, "$percent%", percent, percent < 20, KraftLauncherStatusBar.Tone.MODULE)
        statusLabel?.text = text
    }

    fun showError(message: String) {
        statusBar?.update("资源包重载失败", "失败", 0, false, KraftLauncherStatusBar.Tone.ERROR)
        statusLabel?.text = message
        actionButton?.text = "返回游戏"
        cancelAction = ::dismiss
        dialog?.setCancelable(true)
        dialog?.setOnCancelListener { dismiss() }
    }

    fun dismiss() {
        val current = dialog
        dialog = null
        statusBar = null
        statusLabel = null
        actionButton = null
        cancelAction = null
        current?.dismiss()
    }
}
