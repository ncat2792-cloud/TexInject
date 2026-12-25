package com.vdl.kong520.ui

import android.app.Activity
import android.app.Dialog
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.text.TextUtils
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.Window
import android.view.WindowManager
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.feature.FeatureRegistry
import org.json.JSONObject
import java.util.concurrent.Executor
import kotlin.math.min

/** Vintage kraft material checklist dialog with Chinese item names and live backpack comparison. */
internal object BuildProjectionMaterialsDialog {
    private data class MaterialRow(
        val key: String,
        val displayName: String,
        val total: Long,
        val placed: Long,
        val remaining: Long,
        val owned: Long,
        val missing: Long,
        val enough: Boolean
    )

    private data class Report(
        val ready: Boolean,
        val projecting: Boolean,
        val inventoryAvailable: Boolean,
        val totalTypes: Long,
        val totalRequired: Long,
        val totalPlaced: Long,
        val totalRemaining: Long,
        val totalMissing: Long,
        val rows: List<MaterialRow>
    )

    fun show(activity: Activity, worker: Executor, onError: (String) -> Unit) {
        val ui = KraftScale.context(activity)
        val d = KraftKit.dp(ui, 1)
        val dm = ui.resources.displayMetrics
        var filterMode = 0 // 0 = all, 1 = missing only, 2 = enough only
        var latestReport: Report? = null

        val modal = Dialog(ui).apply {
            requestWindowFeature(Window.FEATURE_NO_TITLE)
            setOwnerActivity(activity)
            setCanceledOnTouchOutside(true)
        }
        val root = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            background = KraftKit.modalSurface(ui, seed = 619L)
            setPadding(d * 16, d * 14, d * 16, d * 12)
        }

        val syncBadge = TextView(ui).apply {
            text = "同步中…"
            textSize = 10f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.vermilion(ui))
            background = KraftKit.badgeStamp(ui)
            setPadding(d * 7, d * 3, d * 7, d * 3)
            setSingleLine(true)
        }
        val closeBtn = TextView(ui).apply {
            text = "×"
            textSize = 17f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            gravity = Gravity.CENTER
            setTextColor(KraftKit.ink(ui))
            background = KraftKit.secondaryButton(ui)
            KraftKit.bindPressFeedback(this)
            setOnClickListener { modal.dismiss() }
        }
        val titleCol = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            addView(TextView(ui).apply {
                text = "MATERIALS · 背包材料核对"
                textSize = 10f
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                setTextColor(KraftKit.vermilion(ui))
            })
            addView(TextView(ui).apply {
                text = "建筑材料清单与背包对比"
                textSize = 17f
                typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
                setTextColor(KraftKit.ink(ui))
            })
        }
        val header = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            addView(titleCol, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginEnd = d * 8 })
            addView(syncBadge, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { marginEnd = d * 6 })
            addView(closeBtn, LinearLayout.LayoutParams(d * 30, d * 30))
        }
        root.addView(header)
        root.addView(KraftKit.giltRule(ui), LinearLayout.LayoutParams(MATCH_PARENT, d * 2).apply {
            topMargin = d * 6
            bottomMargin = d * 8
        })

        val summaryView = TextView(ui).apply {
            text = "正在读取建筑材料与当前背包…"
            textSize = 12f
            setTextColor(KraftKit.ink(ui))
            setLineSpacing(d * 2f, 1f)
            background = KraftSurface(ui, KraftSurface.Role.SLOT, deckled = false, fillAlpha = 248, seed = 621L,
                cornerRadiusDp = 3f, strokeColor = KraftKit.softOutline(ui), strokeWidthDp = 0.8f)
            setPadding(d * 10, d * 7, d * 10, d * 7)
        }
        root.addView(summaryView, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { bottomMargin = d * 8 })

        val listContainer = LinearLayout(ui).apply { orientation = LinearLayout.VERTICAL }

        fun renderList() {
            val report = latestReport ?: return
            listContainer.removeAllViews()
            if (!report.ready || report.rows.isEmpty()) {
                listContainer.addView(TextView(ui).apply {
                    text = "当前尚未加载建筑文件或无可统计材料。"
                    textSize = 12.5f
                    setTextColor(KraftKit.inkMuted(ui))
                    gravity = Gravity.CENTER
                    setPadding(d * 12, d * 24, d * 12, d * 24)
                })
                return
            }
            val filtered = when (filterMode) {
                1 -> report.rows.filter { !it.enough && it.remaining > 0L }
                2 -> report.rows.filter { it.enough || it.remaining == 0L }
                else -> report.rows
            }
            if (filtered.isEmpty()) {
                listContainer.addView(TextView(ui).apply {
                    text = if (filterMode == 1) "所有材料均已在背包中备齐 ✓" else "当前筛选条件下没有材料条目"
                    textSize = 12.5f
                    setTextColor(KraftKit.inkSecondary(ui))
                    gravity = Gravity.CENTER
                    setPadding(d * 12, d * 24, d * 12, d * 24)
                })
                return
            }
            val greenInk = Color.parseColor("#2E6B4F")
            val redInk = KraftKit.vermilion(ui)
            filtered.forEachIndexed { idx, row ->
                val card = LinearLayout(ui).apply {
                    orientation = LinearLayout.HORIZONTAL
                    gravity = Gravity.CENTER_VERTICAL
                    background = KraftSurface(ui,
                        if (idx % 2 == 0) KraftSurface.Role.CARD else KraftSurface.Role.SLOT,
                        deckled = false, fillAlpha = 248, seed = 630L + idx, cornerRadiusDp = 3f,
                        strokeColor = if (row.enough) Color.parseColor("#88B49A") else KraftKit.softOutline(ui),
                        strokeWidthDp = 0.8f)
                    setPadding(d * 10, d * 7, d * 10, d * 7)
                }
                val nameCol = LinearLayout(ui).apply {
                    orientation = LinearLayout.VERTICAL
                    addView(TextView(ui).apply {
                        text = row.displayName
                        textSize = 13f
                        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                        setTextColor(if (row.enough) greenInk else KraftKit.ink(ui))
                        maxLines = 1
                        ellipsize = TextUtils.TruncateAt.END
                    })
                    val detailText = buildString {
                        append("总需 ${row.total}")
                        if (report.projecting) append(" · 已放 ${row.placed} · 还需放 ${row.remaining}")
                        if (report.inventoryAvailable) append(" · 背包已有 ${row.owned}")
                    }
                    addView(TextView(ui).apply {
                        text = detailText
                        textSize = 11f
                        setTextColor(KraftKit.inkSecondary(ui))
                        maxLines = 1
                        ellipsize = TextUtils.TruncateAt.END
                        setPadding(0, d * 2, 0, 0)
                    })
                }
                val statusPill = TextView(ui).apply {
                    textSize = 11f
                    typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                    gravity = Gravity.CENTER
                    setSingleLine(true)
                    setPadding(d * 8, d * 4, d * 8, d * 4)
                    background = KraftKit.badgeStamp(ui)
                    when {
                        row.remaining == 0L -> {
                            text = "已完成 ✓"
                            setTextColor(greenInk)
                        }
                        report.inventoryAvailable && row.enough -> {
                            text = "已齐 ✓"
                            setTextColor(greenInk)
                        }
                        report.inventoryAvailable -> {
                            text = "缺 ${row.missing}"
                            setTextColor(redInk)
                        }
                        else -> {
                            text = "需 ${row.remaining}"
                            setTextColor(KraftKit.ink(ui))
                        }
                    }
                }
                card.addView(nameCol, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginEnd = d * 8 })
                card.addView(statusPill, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
                listContainer.addView(card, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply {
                    if (idx > 0) topMargin = d * 5
                })
            }
        }

        val (filterBar, _) = BuildPanelKit.choiceBar(ui, listOf("全部材料", "仅看缺料", "已备齐"), 0) { idx ->
            filterMode = idx
            renderList()
        }
        root.addView(filterBar, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { bottomMargin = d * 8 })

        val scroll = KraftKit.scrollView(ui).apply {
            isFillViewport = true
            overScrollMode = View.OVER_SCROLL_NEVER
            addView(listContainer, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        }
        root.addView(scroll, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))

        fun refresh() {
            syncBadge.text = "读取中…"
            worker.execute {
                try {
                    val json = FeatureRegistry.query("building", "materials")
                    val report = parseReport(json)
                    activity.runOnUiThread {
                        if (!modal.isShowing) return@runOnUiThread
                        latestReport = report
                        syncBadge.text = if (report.inventoryAvailable) "背包已同步" else "未进入世界"
                        val missingTypes = report.rows.count { !it.enough && it.remaining > 0L }
                        summaryView.text = if (!report.ready) {
                            "尚未载入建筑文件，请先在投影面板选择建筑文件。"
                        } else if (report.inventoryAvailable) {
                            "共 ${report.totalTypes} 种材料 · 总需 ${report.totalRequired} 个" +
                                (if (report.projecting) " · 已放 ${report.totalPlaced} · 还需放 ${report.totalRemaining}" else "") +
                                "\n背包核对：尚缺 $missingTypes 种，共缺 ${report.totalMissing} 个材料"
                        } else {
                            "共 ${report.totalTypes} 种材料 · 总需 ${report.totalRequired} 个\n进入游戏世界后将自动读取背包并实时对比缺料数量"
                        }
                        renderList()
                    }
                } catch (error: NativeFailure) {
                    activity.runOnUiThread {
                        if (modal.isShowing) summaryView.text = error.message ?: "无法读取材料清单"
                        onError(error.message ?: "无法读取材料清单")
                    }
                }
            }
        }

        val footer = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.END or Gravity.CENTER_VERTICAL
            setPadding(0, d * 8, 0, 0)
        }
        val hudBtn = BuildPanelKit.footerButton(ui, "悬浮清单", primary = false) {
            BuildProjectionMaterialOverlay.setEnabled(activity, worker, true)
            modal.dismiss()
        }
        val refreshBtn = BuildPanelKit.footerButton(ui, "刷新背包", primary = false) { refresh() }
        val okBtn = BuildPanelKit.footerButton(ui, "关闭", primary = true) { modal.dismiss() }
        footer.addView(hudBtn)
        footer.addView(refreshBtn, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { marginStart = d * 6 })
        footer.addView(okBtn, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { marginStart = d * 6 })
        root.addView(footer, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))

        modal.setContentView(root)
        modal.setOnShowListener {
            modal.window?.apply {
                setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
                setDimAmount(0.42f)
                addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND)
                val maxW = min(d * 680, (dm.widthPixels * 0.90f).toInt())
                val maxH = min(d * 560, (dm.heightPixels * 0.88f).toInt())
                setLayout(maxW, maxH)
                setGravity(Gravity.CENTER)
            }
            refresh()
        }
        modal.show()
    }

    private fun parseReport(json: JSONObject): Report {
        val arr = json.optJSONArray("materials")
        val list = ArrayList<MaterialRow>(arr?.length() ?: 0)
        if (arr != null) {
            for (i in 0 until arr.length()) {
                val r = arr.getJSONObject(i)
                list += MaterialRow(
                    key = r.optString("key", r.optString("source", "")),
                    displayName = r.optString("displayName", r.optString("source", "")),
                    total = r.optLong("total", r.optLong("count", 0L)),
                    placed = r.optLong("placed", 0L),
                    remaining = r.optLong("remaining", r.optLong("count", 0L)),
                    owned = r.optLong("owned", -1L),
                    missing = r.optLong("missing", r.optLong("count", 0L)),
                    enough = r.optBoolean("enough", false)
                )
            }
        }
        return Report(
            ready = json.optBoolean("ready", false),
            projecting = json.optBoolean("projecting", false),
            inventoryAvailable = json.optBoolean("inventoryAvailable", false),
            totalTypes = json.optLong("totalTypes", list.size.toLong()),
            totalRequired = json.optLong("totalRequired", 0L),
            totalPlaced = json.optLong("totalPlaced", 0L),
            totalRemaining = json.optLong("totalRemaining", 0L),
            totalMissing = json.optLong("totalMissing", 0L),
            rows = list
        )
    }
}
