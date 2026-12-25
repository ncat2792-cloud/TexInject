package com.vdl.kong520.ui

import android.app.Activity
import android.app.Dialog
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.Window
import android.view.WindowManager
import android.view.inputmethod.EditorInfo
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.bridge.ChestStore
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.nativeData
import org.json.JSONArray
import org.json.JSONObject
import java.text.DateFormat
import java.util.Date
import java.util.concurrent.Executor
import kotlin.math.min

/** Horizontal 34%/66% two-pane Chest Memory dialog matching legacy ChestMemoryUi layout. */
internal class ChestMemoryPanel(private val activity: Activity, private val worker: Executor) : Dialog(KraftScale.context(activity)) {
    private val d = KraftKit.dp(context, 1)
    private val query = EditText(context).apply {
        hint = "坐标、物品 ID 或中文名"
        setSingleLine()
        textSize = 13f
        imeOptions = EditorInfo.IME_ACTION_SEARCH
        setTextColor(KraftKit.ink(context))
        setHintTextColor(KraftKit.inkMuted(context))
        KraftKit.styleInput(this)
        setPadding(d * 10, d * 7, d * 10, d * 7)
    }
    private val status = TextView(context).apply {
        text = "等待查询…"
        textSize = 12f
        setTextColor(KraftKit.inkSecondary(context))
        setLineSpacing(d * 2f, 1f)
    }
    private val recordPill = TextView(context).apply {
        text = "● 记录中"
        textSize = 10.5f
        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        gravity = Gravity.CENTER
        setSingleLine(true)
        setPadding(d * 8, d * 3, d * 8, d * 3)
        KraftKit.bindPressFeedback(this)
        setOnClickListener { search(0, toggle = true) }
    }
    private val entries = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }
    private val scroll = KraftKit.scrollView(context).apply {
        isVerticalScrollBarEnabled = true
        overScrollMode = View.OVER_SCROLL_NEVER
        addView(entries)
    }
    private val previous = KraftDialog.button(context, "上一页", primary = false) { search(offset - PAGE) }
    private val next = KraftDialog.button(context, "下一页", primary = false) { search(offset + PAGE) }
    private var offset = 0
    private var generation = 0

    init {
        requestWindowFeature(Window.FEATURE_NO_TITLE)
        setOwnerActivity(activity)
        query.setOnEditorActionListener { _, action, _ ->
            if (action != EditorInfo.IME_ACTION_SEARCH) return@setOnEditorActionListener false
            search(0)
            true
        }

        val dm = context.resources.displayMetrics
        val wide = dm.widthPixels >= d * 520 && dm.widthPixels > dm.heightPixels
        val root = LinearLayout(context).apply {
            orientation = if (wide) LinearLayout.HORIZONTAL else LinearLayout.VERTICAL
            background = KraftKit.modalSurface(context, seed = 331L)
            setPadding(d * 18, d * 14, d * 18, d * 14)
        }

        val titleRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            addView(TextView(context).apply {
                text = "箱子记忆库"
                textSize = 17f
                typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
                setTextColor(KraftKit.ink(context))
                setSingleLine(true)
            }, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
            addView(recordPill, LinearLayout.LayoutParams(WRAP_CONTENT, d * 26))
        }
        val pagerRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            addView(previous, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
            addView(next, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginStart = d * 6 })
        }
        val left = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            addView(titleRow)
            addView(KraftKit.giltRule(context), LinearLayout.LayoutParams(MATCH_PARENT, d * 2).apply {
                topMargin = d * 6
                bottomMargin = d * 10
            })
            addView(query, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
            addView(KraftDialog.button(context, "搜索", primary = true) { search(0) },
                LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = d * 8 })
            addView(status, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = d * 10 })
            addView(pagerRow, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = d * 10 })
            if (wide) addView(View(context), LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
            addView(KraftDialog.button(context, "关闭", primary = false) { dismiss() },
                LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = d * 10 })
        }

        val right = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            background = KraftSurface(context, KraftSurface.Role.SLOT, deckled = false, fillAlpha = 248, seed = 337L,
                cornerRadiusDp = 3f, strokeColor = KraftKit.softOutline(context), strokeWidthDp = 0.9f)
            setPadding(d * 10, d * 8, d * 10, d * 8)
            addView(scroll, LinearLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
        }

        if (wide) {
            root.addView(left, LinearLayout.LayoutParams(0, MATCH_PARENT, 0.34f))
            root.addView(right, LinearLayout.LayoutParams(0, MATCH_PARENT, 0.66f).apply { marginStart = d * 14 })
        } else {
            root.addView(left, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
            root.addView(right, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f).apply { topMargin = d * 10 })
        }
        setContentView(root)
    }

    override fun onStart() {
        super.onStart()
        window?.apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            setDimAmount(0.40f)
            addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND)
            setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_PAN)
            val dm = context.resources.displayMetrics
            setLayout(min(d * 920, (dm.widthPixels * 0.94f).toInt()),
                min(d * 570, (dm.heightPixels * 0.88f).toInt()))
            setGravity(Gravity.CENTER)
        }
        search(0)
    }

    private fun search(start: Int, toggle: Boolean = false) {
        generation++
        val ticket = generation
        val args = JSONArray().put("requestChestMemoryPage").put(query.text.toString()).put(start).put(PAGE)
        previous.isEnabled = false
        next.isEnabled = false
        status.text = "正在查询…"
        worker.execute {
            try {
                if (toggle) nativeData(Native.action("chestMemory", "toggle", "{}"))
                val page = nativeData(Native.action("chestMemory", "search", args.toString()))
                val rows = page.optJSONArray("entries")
                val results = if (rows == null) emptyList() else List(rows.length()) { describe(rows.getJSONObject(it)) }
                activity.runOnUiThread {
                    if (ticket == generation && isShowing) showPage(start, page, results)
                }
            } catch (error: NativeFailure) {
                activity.runOnUiThread { if (ticket == generation && isShowing) status.text = error.message }
            }
        }
    }

    private fun describe(row: JSONObject): Pair<String, String> {
        val location = listOf("x", "y", "z").joinToString(", ") { row.getInt(it).toString() }
        val date = DateFormat.getDateTimeInstance(DateFormat.SHORT, DateFormat.SHORT).format(Date(row.getLong("observedAt")))
        val items = row.getJSONArray("items")
        val labels = List(items.length()) {
            val stack = items.getJSONObject(it)
            val name = ChestStore.itemName(stack.getString("id"), stack.getInt("aux"))
            "$name ×${stack.getInt("count")}"
        }
        val summary = if (labels.isEmpty()) "空箱子" else labels.joinToString("  ·  ")
        return "坐标 ($location) · ${row.getInt("slotCount")} 格 · $date" to summary
    }

    private fun showPage(start: Int, page: JSONObject, rows: List<Pair<String, String>>) {
        entries.removeAllViews()
        val disabled = page.optString("error") == "chest_memory_disabled"
        recordPill.text = if (disabled) "○ 已停用" else "● 记录中"
        recordPill.background = KraftKit.stampButton(context, enabled = !disabled)
        recordPill.setTextColor(if (!disabled) KraftKit.onMoss() else KraftKit.inkSecondary(context))
        status.text = when {
            disabled -> "箱子记忆已停用，点击右上印章开启记录"
            !page.getBoolean("ready") -> "等待进入存档"
            rows.isEmpty() -> "没有匹配的箱子记录"
            else -> "第 ${start / PAGE + 1} 页 · 当前页 ${rows.size} 个容器"
        }
        if (rows.isEmpty()) {
            entries.addView(TextView(context).apply {
                text = if (disabled) "已停用箱子记忆记录。" else "暂无匹配的容器记录。\n打开游戏内的箱子、木桶或潜影盒即可自动收录。"
                textSize = 12.5f
                setTextColor(KraftKit.inkMuted(context))
                setPadding(d * 10, d * 12, d * 10, d * 12)
                setLineSpacing(d * 3f, 1f)
            })
        } else {
            rows.forEachIndexed { idx, (location, items) ->
                val card = LinearLayout(context).apply {
                    orientation = LinearLayout.VERTICAL
                    background = KraftSurface(context, KraftSurface.Role.CARD, deckled = false, fillAlpha = 252,
                        seed = 341L + idx, cornerRadiusDp = 2.5f, strokeColor = KraftKit.softOutline(context), strokeWidthDp = 0.8f)
                    setPadding(d * 11, d * 8, d * 11, d * 9)
                    addView(TextView(context).apply {
                        text = location
                        textSize = 12.5f
                        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                        setTextColor(KraftKit.ink(context))
                    })
                    addView(TextView(context).apply {
                        text = items
                        textSize = 11.5f
                        setTextColor(KraftKit.inkSecondary(context))
                        setPadding(0, d * 4, 0, 0)
                        setLineSpacing(d * 2f, 1f)
                    })
                }
                entries.addView(card, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply {
                    if (idx > 0) topMargin = d * 7
                })
            }
        }
        scroll.scrollTo(0, 0)
        offset = start
        previous.isEnabled = start > 0 && page.getBoolean("ready")
        previous.alpha = if (previous.isEnabled) 1f else 0.45f
        next.isEnabled = page.optBoolean("hasMore")
        next.alpha = if (next.isEnabled) 1f else 0.45f
    }

    private companion object { const val PAGE = 4 }
}
