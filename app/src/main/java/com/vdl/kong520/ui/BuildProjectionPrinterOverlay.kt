package com.vdl.kong520.ui

import android.R.attr.progressBarStyleHorizontal
import android.app.Activity
import android.app.Dialog
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.os.Handler
import android.os.Looper
import android.text.TextUtils
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.Window
import android.view.WindowManager
import android.widget.CheckBox
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.SeekBar
import android.widget.TextView
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.feature.FeatureRegistry
import com.vdl.kong520.settings.SettingsStore
import org.json.JSONObject
import java.lang.ref.WeakReference
import java.util.Locale
import java.util.concurrent.Executor

/** Compact draggable kraft HUD for the survival Building Projection Printer. */
internal object BuildProjectionPrinterOverlay {
    private const val POS_KEY = "projection_printer"
    private const val MIN_RATE = 1
    private const val MAX_RATE = 20
    private const val POLL_MS = 350L

    private val handler = Handler(Looper.getMainLooper())
    private var dialog: Dialog? = null
    private var ownerRef: WeakReference<Activity>? = null
    private var ticker: Runnable? = null

    fun isEnabled(activity: Activity): Boolean = SettingsStore.open(activity).projectionPrinterOverlay

    fun setVisible(activity: Activity, worker: Executor, visible: Boolean) {
        SettingsStore.open(activity).setProjectionPrinterOverlay(visible)
        if (visible) show(activity, worker) else hide()
    }

    fun showIfEnabled(activity: Activity, worker: Executor) {
        if (isEnabled(activity)) show(activity, worker)
    }

    fun show(activity: Activity, worker: Executor) {
        if (Looper.myLooper() != Looper.getMainLooper()) {
            handler.post { show(activity, worker) }
            return
        }
        if (activity.isFinishing || activity.isDestroyed) return
        if (ownerRef?.get() === activity && dialog?.isShowing == true) return
        hide()
        createWindow(activity, worker)
    }

    fun hide() {
        if (Looper.myLooper() != Looper.getMainLooper()) {
            handler.post { hide() }
            return
        }
        ticker?.let(handler::removeCallbacks)
        ticker = null
        ownerRef = null
        val current = dialog
        dialog = null
        if (current != null && current.isShowing) {
            try { current.dismiss() } catch (_: IllegalArgumentException) {}
        }
    }

    private fun createWindow(activity: Activity, worker: Executor) {
        val ui = KraftScale.context(activity)
        val d = KraftKit.dp(ui, 1)
        val dm = ui.resources.displayMetrics
        val panelWidth = minOf(d * 204, (dm.widthPixels * 0.72f).toInt()).coerceAtLeast(d * 184)
        val store = SettingsStore.open(ui)
        val savedPos = store.overlayPosition(POS_KEY, d * 12, d * 116)
        var winX = savedPos.x.coerceIn(0, (dm.widthPixels - panelWidth).coerceAtLeast(0))
        var winY = savedPos.y.coerceAtLeast(0)
        var syncing = false
        var rateExpanded = false
        var inFlight = false
        var closed = false

        val overlay = Dialog(ui).apply {
            requestWindowFeature(Window.FEATURE_NO_TITLE)
            setCancelable(false)
            setCanceledOnTouchOutside(false)
        }
        val root = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            isClickable = true
            background = KraftSurface(ui, KraftSurface.Role.CARD, deckled = false, fillAlpha = 242,
                seed = 751L, cornerRadiusDp = 6f, strokeColor = KraftKit.softOutline(ui), strokeWidthDp = 1f)
            setPadding(d * 9, d * 8, d * 9, d * 9)
            elevation = d * 7f
        }

        val dragHeader = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(0, 0, 0, d * 3)
        }
        dragHeader.addView(TextView(ui).apply {
            text = "投影打印机 · 拖动 ↕"
            textSize = 10f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.vermilion(ui))
        }, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        val closeBtn = TextView(ui).apply {
            text = "×"
            textSize = 13f
            gravity = Gravity.CENTER
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.ink(ui))
            background = KraftKit.secondaryButton(ui)
            setOnClickListener { setVisible(activity, worker, false) }
        }
        dragHeader.addView(closeBtn, LinearLayout.LayoutParams(d * 22, d * 22))
        root.addView(dragHeader)

        val switchRow = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        val enableBox = CheckBox(ui).apply {
            text = "启用打印"
            textSize = 12f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.ink(ui))
            KraftKit.styleCheckBox(this)
            minHeight = 0
            minimumHeight = 0
        }
        val stateBadge = TextView(ui).apply {
            text = "已关闭"
            textSize = 10f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            gravity = Gravity.END or Gravity.CENTER_VERTICAL
            setTextColor(KraftKit.inkMuted(ui))
            maxLines = 1
        }
        switchRow.addView(enableBox, LinearLayout.LayoutParams(0, d * 30, 1f))
        switchRow.addView(stateBadge, LinearLayout.LayoutParams(WRAP_CONTENT, d * 30))
        root.addView(switchRow)

        val progressBar = ProgressBar(ui, null, progressBarStyleHorizontal).apply {
            max = 1000
            progressDrawable = KraftKit.progressTrack(ui)
            progressTintList = null
            progressBackgroundTintList = null
        }
        root.addView(progressBar, LinearLayout.LayoutParams(MATCH_PARENT, d * 5).apply { topMargin = d * 2 })

        val progressText = TextView(ui).apply {
            text = "正在读取打印进度…"
            textSize = 9.5f
            setTextColor(KraftKit.inkSecondary(ui))
            maxLines = 1
            ellipsize = TextUtils.TruncateAt.END
            setPadding(0, d * 4, 0, 0)
        }
        root.addView(progressText)

        val detailText = TextView(ui).apply {
            text = "靠近投影后将自动放置背包中的合法方块"
            textSize = 9.5f
            setTextColor(KraftKit.inkMuted(ui))
            maxLines = 1
            ellipsize = TextUtils.TruncateAt.END
            setPadding(0, d * 2, 0, 0)
        }
        root.addView(detailText)

        val speedToggle = TextView(ui).apply {
            text = "速度 · 4/秒  调整 ▾"
            textSize = 10f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            gravity = Gravity.CENTER_VERTICAL
            setTextColor(KraftKit.vermilion(ui))
            background = KraftKit.secondaryButton(ui)
            setPadding(d * 7, d * 4, d * 7, d * 4)
        }
        root.addView(speedToggle, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = d * 5 })

        val speedPanel = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            visibility = View.GONE
            setPadding(0, d * 4, 0, 0)
        }
        val rateLabel = TextView(ui).apply {
            text = "速度上限 · 4 方块/秒"
            textSize = 9.5f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.vermilion(ui))
        }
        val rateSeek = SeekBar(ui).apply {
            max = MAX_RATE - MIN_RATE
            progress = 3
            progressDrawable = KraftKit.brassRulerTrack(ui)
            thumb = KraftKit.brassThumb(ui)
            splitTrack = false
        }
        val pullBox = CheckBox(ui).apply {
            text = "自动从背包提取材料"
            textSize = 10.5f
            setTextColor(KraftKit.ink(ui))
            KraftKit.styleCheckBox(this)
            isChecked = true
            minHeight = 0
            minimumHeight = 0
        }
        speedPanel.addView(rateLabel)
        speedPanel.addView(rateSeek, LinearLayout.LayoutParams(MATCH_PARENT, d * 24))
        speedPanel.addView(pullBox)
        root.addView(speedPanel)

        fun renderRate(value: Int) {
            rateLabel.text = "速度上限 · $value 方块/秒"
            speedToggle.text = "速度 · $value/秒  ${if (rateExpanded) "收起 ▲" else "调整 ▾"}"
        }
        speedToggle.setOnClickListener {
            rateExpanded = !rateExpanded
            speedPanel.visibility = if (rateExpanded) View.VISIBLE else View.GONE
            renderRate((rateSeek.progress + MIN_RATE).coerceIn(MIN_RATE, MAX_RATE))
        }

        fun sendConfig(patch: JSONObject) {
            if (syncing) return
            worker.execute {
                val res = try { FeatureRegistry.action("building", "configurePrinter", patch) } catch (_: NativeFailure) { null }
                if (res != null) handler.post { if (!closed && dialog === overlay && overlay.isShowing) { /* next render */ } }
            }
        }

        enableBox.setOnCheckedChangeListener { _, checked ->
            if (!syncing) sendConfig(JSONObject().put("enabled", checked))
        }
        pullBox.setOnCheckedChangeListener { _, checked ->
            if (!syncing) sendConfig(JSONObject().put("pullFromBackpack", checked))
        }
        rateSeek.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(seekBar: SeekBar?, progress: Int, fromUser: Boolean) {
                renderRate((progress + MIN_RATE).coerceIn(MIN_RATE, MAX_RATE))
            }
            override fun onStartTrackingTouch(seekBar: SeekBar?) = Unit
            override fun onStopTrackingTouch(seekBar: SeekBar?) {
                if (!syncing && seekBar != null) {
                    sendConfig(JSONObject().put("rate", (seekBar.progress + MIN_RATE).coerceIn(MIN_RATE, MAX_RATE)))
                }
            }
        })

        fun render(json: JSONObject) {
            syncing = true
            try {
                val enabled = json.optBoolean("enabled", false)
                val rate = json.optInt("rate", 4).coerceIn(MIN_RATE, MAX_RATE)
                val pull = json.optBoolean("pullFromBackpack", true)
                val state = json.optString("state", "off")
                val status = json.optString("status", "")
                val total = json.optLong("total", 0L).coerceAtLeast(0L)
                val placed = json.optLong("placed", 0L).coerceAtLeast(0L).let { if (total > 0L) it.coerceAtMost(total) else it }
                val skipped = json.optLong("skipped", 0L).coerceAtLeast(0L)

                if (enableBox.isChecked != enabled) enableBox.isChecked = enabled
                if (pullBox.isChecked != pull) pullBox.isChecked = pull
                if (!rateSeek.isPressed && rateSeek.progress != rate - MIN_RATE) rateSeek.progress = rate - MIN_RATE
                renderRate(rate)

                val pct = if (total > 0L) ((placed * 1000L) / total).toInt().coerceIn(0, 1000) else 0
                progressBar.progress = pct
                progressText.text = if (total > 0L) {
                    String.format(Locale.ROOT, "%d / %d · 跳过 %d · %.1f%%", placed, total, skipped, pct / 10f)
                } else {
                    "当前显示范围无待打印方块"
                }
                stateBadge.text = stateLabel(state, enabled)
                stateBadge.setTextColor(stateColor(activity, state, enabled))
                detailText.text = status.ifBlank { defaultStatus(state, enabled) }
            } finally {
                syncing = false
            }
        }

        fun moveWindow(nx: Int, ny: Int, save: Boolean) {
            val h = root.height.takeIf { it > 0 } ?: d * 140
            winX = nx.coerceIn(0, (dm.widthPixels - panelWidth).coerceAtLeast(0))
            winY = ny.coerceIn(0, (dm.heightPixels - h).coerceAtLeast(0))
            overlay.window?.attributes = overlay.window?.attributes?.apply { x = winX; y = winY }
            if (save) store.saveOverlayPosition(POS_KEY, winX, winY)
        }
        dragHeader.setOnTouchListener(object : View.OnTouchListener {
            private var downX = 0f
            private var downY = 0f
            private var startX = 0
            private var startY = 0
            override fun onTouch(v: View, e: MotionEvent): Boolean = when (e.actionMasked) {
                MotionEvent.ACTION_DOWN -> { downX = e.rawX; downY = e.rawY; startX = winX; startY = winY; true }
                MotionEvent.ACTION_MOVE -> { moveWindow(startX + (e.rawX - downX).toInt(), startY + (e.rawY - downY).toInt(), false); true }
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> { moveWindow(winX, winY, true); v.performClick(); true }
                else -> true
            }
        })

        overlay.setContentView(root)
        overlay.window?.apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND)
            addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL or
                WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN)
            setGravity(Gravity.TOP or Gravity.START)
            attributes = attributes.apply { x = winX; y = winY }
        }
        try { overlay.show() } catch (_: WindowManager.BadTokenException) { return }
        overlay.window?.setLayout(panelWidth, WRAP_CONTENT)
        dialog = overlay
        ownerRef = WeakReference(activity)
        overlay.setOnDismissListener {
            closed = true
            if (dialog === overlay) {
                ticker?.let(handler::removeCallbacks)
                ticker = null
                dialog = null
                ownerRef = null
            }
        }

        val task = object : Runnable {
            override fun run() {
                if (closed || dialog !== overlay || !overlay.isShowing || activity.isFinishing || activity.isDestroyed) return
                if (!inFlight) {
                    inFlight = true
                    worker.execute {
                        val snap = try { FeatureRegistry.query("building", "printer") } catch (_: NativeFailure) { null }
                        handler.post {
                            inFlight = false
                            if (!closed && dialog === overlay && overlay.isShowing && snap != null) render(snap)
                        }
                    }
                }
                handler.postDelayed(this, POLL_MS)
            }
        }
        ticker = task
        task.run()
    }

    private fun stateLabel(state: String, enabled: Boolean): String = when {
        !enabled || state == "off" -> "已关闭"
        state == "running" -> "打印中"
        state == "waiting_material" -> "缺少材料"
        state == "waiting_support" -> "等待支撑"
        state == "complete" -> "已完成"
        state == "error" -> "不可用"
        else -> "待命"
    }

    private fun stateColor(activity: Activity, state: String, enabled: Boolean): Int = when {
        !enabled || state == "off" -> KraftKit.inkMuted(activity)
        state == "running" -> KraftKit.vermilion(activity)
        state == "complete" -> Color.parseColor("#2E6B4F")
        state == "waiting_material" || state == "waiting_support" -> Color.parseColor("#A76728")
        state == "error" -> Color.parseColor("#B34C42")
        else -> KraftKit.ink(activity)
    }

    private fun defaultStatus(state: String, enabled: Boolean): String = when {
        !enabled || state == "off" -> "打开后按投影范围自动放置合法方块"
        state == "running" -> "正在自动取材并放置方块"
        state == "waiting_material" -> "背包与快捷栏暂无附近所需材料"
        state == "waiting_support" -> "附近目标缺少可点击支撑面"
        state == "complete" -> "当前范围可打印方块已全部完成"
        state == "error" -> "打印机暂不可用，请检查游戏状态"
        else -> "靠近投影方块后将自动打印"
    }
}
