package com.vdl.kong520.ui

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
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.feature.FeatureRegistry
import com.vdl.kong520.settings.SettingsStore
import org.json.JSONObject
import java.lang.ref.WeakReference
import java.util.concurrent.Executor

/** Compact draggable kraft floating HUD showing paginated Chinese projection materials vs live backpack. */
internal object BuildProjectionMaterialOverlay {
    private const val POS_KEY = "projection_materials"
    private const val ROWS_PER_PAGE = 8
    private const val POLL_MS = 750L

    private data class RowViews(val box: LinearLayout, val name: TextView, val counts: TextView)

    private val handler = Handler(Looper.getMainLooper())
    private var dialog: Dialog? = null
    private var ownerRef: WeakReference<Activity>? = null
    private var ticker: Runnable? = null

    fun isEnabled(activity: Activity): Boolean = SettingsStore.open(activity).projectionMaterialOverlay

    fun setEnabled(activity: Activity, worker: Executor, enabled: Boolean) {
        SettingsStore.open(activity).setProjectionMaterialOverlay(enabled)
        if (enabled) show(activity, worker) else hide()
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
        val panelWidth = minOf(d * 276, (dm.widthPixels * 0.78f).toInt()).coerceAtLeast(d * 216)
        val store = SettingsStore.open(ui)
        val savedPos = store.overlayPosition(POS_KEY, (dm.widthPixels - panelWidth - d * 12).coerceAtLeast(0), d * 28)
        var winX = savedPos.x.coerceIn(0, (dm.widthPixels - panelWidth).coerceAtLeast(0))
        var winY = savedPos.y.coerceAtLeast(0)
        var currentPage = 0
        var pageCount = 1
        var inFlight = false
        var closed = false

        val overlay = Dialog(ui).apply {
            requestWindowFeature(Window.FEATURE_NO_TITLE)
            setCancelable(false)
            setCanceledOnTouchOutside(false)
        }
        val root = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            background = KraftSurface(ui, KraftSurface.Role.CARD, deckled = false, fillAlpha = 236,
                seed = 701L, cornerRadiusDp = 6f, strokeColor = KraftKit.softOutline(ui), strokeWidthDp = 1f)
            setPadding(d * 9, d * 8, d * 9, d * 8)
            elevation = d * 6f
        }
        val dragHeader = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(0, 0, 0, d * 3)
        }
        dragHeader.addView(TextView(ui).apply {
            text = "材料清单 · 拖动 ↕"
            textSize = 11f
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
            setOnClickListener { setEnabled(activity, worker, false) }
        }
        dragHeader.addView(closeBtn, LinearLayout.LayoutParams(d * 22, d * 22))
        root.addView(dragHeader)

        val summary = TextView(ui).apply {
            text = "正在核对材料与背包…"
            textSize = 9.5f
            setTextColor(KraftKit.inkSecondary(ui))
            maxLines = 1
            ellipsize = TextUtils.TruncateAt.END
            setPadding(0, 0, 0, d * 4)
        }
        root.addView(summary)

        val rows = ArrayList<RowViews>(ROWS_PER_PAGE)
        repeat(ROWS_PER_PAGE) { idx ->
            val box = LinearLayout(ui).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setPadding(d * 6, d * 2, d * 6, d * 2)
                background = KraftSurface(ui, if (idx % 2 == 0) KraftSurface.Role.CARD else KraftSurface.Role.SLOT,
                    deckled = false, fillAlpha = 230, seed = 710L + idx, cornerRadiusDp = 3f)
            }
            val name = TextView(ui).apply {
                textSize = 10f
                setTextColor(KraftKit.ink(ui))
                maxLines = 1
                ellipsize = TextUtils.TruncateAt.END
            }
            val counts = TextView(ui).apply {
                textSize = 9.5f
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                gravity = Gravity.END or Gravity.CENTER_VERTICAL
                setTextColor(KraftKit.vermilion(ui))
                maxLines = 1
            }
            box.addView(name, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginEnd = d * 6 })
            box.addView(counts, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
            root.addView(box, LinearLayout.LayoutParams(MATCH_PARENT, d * 22).apply { if (idx > 0) topMargin = d * 2 })
            rows += RowViews(box, name, counts)
        }

        val pager = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(0, d * 6, 0, 0)
        }
        val prevBtn = BuildPanelKit.compactButton(ui, "‹ 上页") {
            if (currentPage > 0) {
                currentPage--
            }
        }
        val pageLabel = TextView(ui).apply {
            text = "1 / 1"
            textSize = 10f
            gravity = Gravity.CENTER
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.inkSecondary(ui))
        }
        val nextBtn = BuildPanelKit.compactButton(ui, "下页 ›") {
            if (currentPage + 1 < pageCount) {
                currentPage++
            }
        }
        pager.addView(prevBtn, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
        pager.addView(pageLabel, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        pager.addView(nextBtn, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
        root.addView(pager)

        val greenInk = Color.parseColor("#2E6B4F")
        fun render(json: JSONObject) {
            val ready = json.optBoolean("ready", false)
            val arr = json.optJSONArray("materials")
            val totalRows = arr?.length() ?: 0
            if (!ready || arr == null || totalRows == 0) {
                summary.text = "尚未加载建筑投影"
                pageCount = 1
                currentPage = 0
                rows.forEach { it.name.text = ""; it.counts.text = "" }
                pageLabel.text = "0 / 0"
                return
            }
            val invReady = json.optBoolean("inventoryAvailable", false)
            val totalTypes = json.optLong("totalTypes", totalRows.toLong())
            val totalReq = json.optLong("totalRequired", 0L)
            val totalMissing = json.optLong("totalMissing", 0L)
            summary.text = if (invReady) "共 ${totalTypes} 种 · 总需 $totalReq · 还缺 $totalMissing"
            else "共 ${totalTypes} 种 · 总需 $totalReq（未同步背包）"

            pageCount = ((totalRows + ROWS_PER_PAGE - 1) / ROWS_PER_PAGE).coerceAtLeast(1)
            currentPage = currentPage.coerceIn(0, pageCount - 1)
            val start = currentPage * ROWS_PER_PAGE
            rows.forEachIndexed { slot, rv ->
                val idx = start + slot
                if (idx >= totalRows) {
                    rv.name.text = ""
                    rv.counts.text = ""
                    return@forEachIndexed
                }
                val item = arr.getJSONObject(idx)
                val label = item.optString("displayName", item.optString("key", ""))
                val rem = item.optLong("remaining", item.optLong("total", 0L))
                val owned = item.optLong("owned", -1L)
                val missing = item.optLong("missing", rem)
                val enough = item.optBoolean("enough", false) || rem == 0L
                rv.name.text = label
                rv.name.setTextColor(if (enough) greenInk else KraftKit.ink(ui))
                rv.counts.text = when {
                    rem == 0L -> "已放完 ✓"
                    invReady && enough -> "需$rem · 有$owned ✓"
                    invReady -> "需$rem · 有$owned · 缺$missing"
                    else -> "总需$rem"
                }
                rv.counts.setTextColor(if (enough) greenInk else KraftKit.vermilion(ui))
            }
            pageLabel.text = "${currentPage + 1} / $pageCount"
            prevBtn.alpha = if (currentPage > 0) 1f else 0.45f
            nextBtn.alpha = if (currentPage + 1 < pageCount) 1f else 0.45f
        }

        fun pollOnce() {
            if (inFlight || closed) return
            inFlight = true
            worker.execute {
                val res = try { FeatureRegistry.query("building", "materials") } catch (_: NativeFailure) { null }
                handler.post {
                    inFlight = false
                    if (closed || dialog !== overlay || !overlay.isShowing) return@post
                    if (res != null) render(res)
                }
            }
        }
        prevBtn.setOnClickListener {
            if (currentPage > 0) {
                currentPage--
                pollOnce()
            }
        }
        nextBtn.setOnClickListener {
            if (currentPage + 1 < pageCount) {
                currentPage++
                pollOnce()
            }
        }

        fun moveWindow(nx: Int, ny: Int, save: Boolean) {
            val h = root.height.takeIf { it > 0 } ?: d * 240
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
                pollOnce()
                handler.postDelayed(this, POLL_MS)
            }
        }
        ticker = task
        pollOnce()
        handler.postDelayed(task, POLL_MS)
    }
}
