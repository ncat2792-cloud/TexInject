package com.vdl.kong520.ui

import android.R.attr.progressBarStyleHorizontal
import android.app.Activity
import android.app.Dialog
import android.content.res.ColorStateList
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.Window
import android.view.WindowManager
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.TextView
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.feature.FeatureRegistry
import org.json.JSONObject
import java.lang.ref.WeakReference
import java.util.Locale
import java.util.concurrent.Executor

/** Non-interactive Kraft-styled top-right progress overlay for building and pixel-art imports. */
internal object BuildImportProgressOverlay {
    private val main = Handler(Looper.getMainLooper())
    private var dialog: Dialog? = null
    private var ownerRef: WeakReference<Activity>? = null
    private var pollTask: Runnable? = null
    private var activeToken = 0L

    fun show(
        activity: Activity,
        worker: Executor,
        sourceFileName: String? = null,
        pixelArt: Boolean = false,
        parsingOnly: Boolean = false
    ) {
        if (activity.isFinishing || activity.isDestroyed) return
        hide()

        val ui = KraftScale.context(activity)
        val token = ++activeToken
        val overlay = Dialog(activity).apply {
            requestWindowFeature(Window.FEATURE_NO_TITLE)
            setCancelable(false)
        }
        overlay.setOnDismissListener {
            if (dialog === overlay) {
                pollTask?.let(main::removeCallbacks)
                pollTask = null
                dialog = null
                ownerRef = null
            }
        }

        val root = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(KraftKit.dp(ui, 13), KraftKit.dp(ui, 11), KraftKit.dp(ui, 13), KraftKit.dp(ui, 11))
            background = KraftKit.hudSurface(ui, seed = 233L)
        }
        val titleView = TextView(ui).apply {
            text = if (pixelArt) "像素画导入进度" else "建筑导入进度"
            textSize = 11f
            typeface = Typeface.DEFAULT_BOLD
            letterSpacing = 0.02f
            setTextColor(KraftKit.vermilion(ui))
        }
        val stateView = TextView(ui).apply {
            text = if (parsingOnly) "正在解析建筑" else "正在准备导入"
            textSize = 12f
            typeface = Typeface.DEFAULT_BOLD
            setTextColor(KraftKit.ink(ui))
            setPadding(0, KraftKit.dp(ui, 5), 0, 0)
        }
        val elapsedView = TextView(ui).apply {
            textSize = 10f
            typeface = Typeface.DEFAULT_BOLD
            gravity = Gravity.END or Gravity.CENTER_VERTICAL
            setTextColor(KraftKit.vermilion(ui))
            setPadding(KraftKit.dp(ui, 8), KraftKit.dp(ui, 5), 0, 0)
            visibility = View.GONE
        }
        val stateRow = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        stateRow.addView(stateView, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        stateRow.addView(elapsedView, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT))

        val progressBar = ProgressBar(ui, null, progressBarStyleHorizontal).apply {
            max = 100
            progressTintList = ColorStateList.valueOf(KraftKit.vermilion(ui))
            progressBackgroundTintList = ColorStateList.valueOf(KraftKit.slotColor(ui))
        }
        val countView = TextView(ui).apply {
            textSize = 10f
            setTextColor(KraftKit.inkSecondary(ui))
            setPadding(0, KraftKit.dp(ui, 8), 0, 0)
            text = if (parsingOnly) "文件名：${sourceFileName.orEmpty().ifEmpty { "未知文件" }}" else "已导入 0 / 0 方块 · 0%"
        }
        val detailView = TextView(ui).apply {
            textSize = 10f
            setTextColor(KraftKit.inkSecondary(ui))
            setPadding(0, KraftKit.dp(ui, 3), 0, 0)
            text = if (parsingOnly) "正在读取建筑" else "准备就绪"
        }

        root.addView(titleView)
        root.addView(stateRow)
        root.addView(
            progressBar,
            LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, KraftKit.dp(ui, 6)).apply {
                topMargin = KraftKit.dp(ui, 8)
            }
        )
        root.addView(countView)
        root.addView(detailView)
        overlay.setContentView(root)
        overlay.show()

        overlay.window?.let { window ->
            window.setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            window.clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND)
            window.addFlags(
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or
                    WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE or
                    WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
            )
            window.setGravity(Gravity.TOP or Gravity.END)
            window.attributes = window.attributes.apply {
                x = KraftKit.dp(ui, 16)
                y = KraftKit.dp(ui, 58)
            }
            window.setLayout(KraftKit.dp(ui, 240), ViewGroup.LayoutParams.WRAP_CONTENT)
        }

        dialog = overlay
        ownerRef = WeakReference(activity)

        var fileName = sourceFileName?.trim()?.takeIf { it.isNotEmpty() } ?: "未知文件"
        var startedAtMs = SystemClock.elapsedRealtime()
        var activeTimerRunning = false
        var accumulatedMs = 0L
        var observedActive = false
        var terminalScheduled = false

        fun scheduleHide(delayMs: Long) {
            if (terminalScheduled) return
            terminalScheduled = true
            main.postDelayed({
                if (activeToken == token && dialog === overlay) hide()
            }, delayMs)
        }

        fun applySnapshot(snapshot: JSONObject) {
            val phase = snapshot.optString("state", "idle")
            val nativeFile = snapshot.optString("fileName", "").trim()
            if (nativeFile.isNotEmpty()) fileName = nativeFile
            val confirmed = snapshot.optLong("confirmed", 0L).coerceAtLeast(0L)
            val total = snapshot.optLong("total", 0L).coerceAtLeast(0L)
            val mapCompleted = snapshot.optLong("mapCompleted", 0L).coerceAtLeast(0L)
            val mapTotal = snapshot.optLong("mapTotal", 0L).coerceAtLeast(0L)
            val detail = snapshot.optString("stageDetail", "").trim()
            val percent = when {
                mapTotal > 0L -> ((mapCompleted * 100L) / mapTotal).toInt().coerceIn(0, 100)
                total > 0L -> ((confirmed * 100L) / total).toInt().coerceIn(0, 100)
                else -> 0
            }

            val nowMs = SystemClock.elapsedRealtime()
            val timingActive = phase == "parsing" || phase == "capturing" || phase == "running" || phase == "waiting"
            if (timingActive) {
                observedActive = true
                if (!activeTimerRunning) {
                    startedAtMs = nowMs
                    activeTimerRunning = true
                }
            } else if (activeTimerRunning) {
                accumulatedMs += (nowMs - startedAtMs).coerceAtLeast(0L)
                activeTimerRunning = false
            }
            val elapsedMs = accumulatedMs + if (activeTimerRunning) (nowMs - startedAtMs).coerceAtLeast(0L) else 0L

            if (parsingOnly && phase == "idle") {
                hide()
                return
            }

            if (elapsedMs > 0L || activeTimerRunning) {
                elapsedView.text = "耗时 ${formatElapsed(elapsedMs / 1000L)}"
                elapsedView.visibility = View.VISIBLE
            } else {
                elapsedView.visibility = View.GONE
            }

            if (phase == "completed") {
                stateView.text = "导入完成"
                elapsedView.visibility = View.GONE
                progressBar.visibility = View.GONE
                countView.text = "文件名：$fileName"
                val doneCount = if (total > 0L) total else confirmed
                val avgSpeed = doneCount.toDouble() * 1000.0 / elapsedMs.coerceAtLeast(1L)
                val mapSuffix = if (mapTotal > 0L) "（地图 ${formatCount(mapTotal)} 张）" else ""
                detailView.text = "总耗时：${formatElapsed(elapsedMs / 1000L)}\n" +
                    "方块数：${formatCount(doneCount)}$mapSuffix\n" +
                    "平均速度：${formatSpeed(avgSpeed)} 方块/秒"
                scheduleHide(5000L)
                return
            }

            progressBar.visibility = View.VISIBLE
            progressBar.isIndeterminate = phase == "parsing"
            if (phase != "parsing") progressBar.progress = percent
            stateView.text = phaseLabel(phase)
            countView.text = when {
                phase == "parsing" -> "文件名：$fileName"
                mapTotal > 0L -> "方块总数 ${formatCount(total)} · 制图 $mapCompleted / $mapTotal 张"
                else -> "已导入 ${formatCount(confirmed)} / ${formatCount(total)} 方块 · $percent%"
            }
            detailView.text = detail.ifEmpty { fallbackDetail(phase) }

            if (phase == "failed" || phase == "cancelled" || phase == "uncertain") {
                scheduleHide(3000L)
            } else if (phase == "idle" && observedActive) {
                scheduleHide(1500L)
            }
        }

        val runner = object : Runnable {
            override fun run() {
                if (activeToken != token || dialog !== overlay || !overlay.isShowing) return
                val owner = ownerRef?.get()
                if (owner == null || owner.isFinishing || owner.isDestroyed) {
                    hide()
                    return
                }
                worker.execute {
                    val snapshot = try {
                        FeatureRegistry.query("building", "execution")
                    } catch (_: NativeFailure) {
                        null
                    }
                    main.post {
                        if (activeToken != token || dialog !== overlay || !overlay.isShowing) return@post
                        if (snapshot != null) applySnapshot(snapshot)
                        if (!terminalScheduled && dialog === overlay && overlay.isShowing) {
                            main.postDelayed(this, 350L)
                        }
                    }
                }
            }
        }
        pollTask = runner
        main.post(runner)
    }

    fun hide() {
        ++activeToken
        pollTask?.let(main::removeCallbacks)
        pollTask = null
        ownerRef = null
        dialog?.let { current ->
            dialog = null
            if (current.isShowing) current.dismiss()
        }
    }

    private fun phaseLabel(phase: String): String = when (phase) {
        "parsing" -> "正在解析建筑"
        "capturing" -> "采集撤销快照中"
        "running", "waiting" -> "正在导入"
        "completed" -> "导入完成"
        "failed" -> "导入失败"
        "cancelled" -> "已取消"
        "uncertain" -> "状态待确认"
        else -> "等待导入"
    }

    private fun fallbackDetail(phase: String): String = when (phase) {
        "parsing" -> "正在读取建筑"
        "capturing" -> "正在采集撤销快照"
        "running", "waiting" -> "正在执行方块指令（/fill）"
        "completed" -> "任务已完成"
        "failed" -> "导入失败，请查看导入界面"
        "cancelled" -> "已取消导入"
        else -> "准备就绪"
    }

    private fun formatCount(value: Long): String = String.format(Locale.ROOT, "%,d", value)
    private fun formatSpeed(value: Double): String = String.format(Locale.ROOT, "%.1f", value)
    private fun formatElapsed(totalSeconds: Long): String {
        val hours = totalSeconds / 3600L
        val minutes = (totalSeconds % 3600L) / 60L
        val seconds = totalSeconds % 60L
        return String.format(Locale.ROOT, "%02d:%02d:%02d", hours, minutes, seconds)
    }
}
