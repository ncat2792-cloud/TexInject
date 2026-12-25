package com.vdl.kong520.ui

import android.app.Activity
import android.app.Dialog
import android.graphics.Typeface
import android.os.Handler
import android.os.Looper
import android.view.Window
import android.view.inputmethod.EditorInfo
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.feature.FeatureRegistry
import org.json.JSONObject
import java.util.concurrent.Executor

internal class ChestPagerSearch(
    activity: Activity,
    private val worker: Executor,
    private val session: String,
    private val locate: (Int) -> Unit,
    private val fetch: (JSONObject) -> Unit
) : Dialog(KraftScale.context(activity)) {
    private val main = Handler(Looper.getMainLooper())
    private val input = EditText(context).apply {
        hint = "物品名称或 ID"
        setSingleLine()
        imeOptions = EditorInfo.IME_ACTION_SEARCH
        setTextColor(KraftKit.ink(context))
        setHintTextColor(KraftKit.inkMuted(context))
        KraftKit.styleInput(this)
        val pad = KraftKit.dp(context, 10)
        setPadding(pad, KraftKit.dp(context, 7), pad, KraftKit.dp(context, 7))
        setOnEditorActionListener { _, action, _ ->
            if (action == EditorInfo.IME_ACTION_SEARCH) { search(0); true } else false
        }
    }
    private val summary = TextView(context).apply { setTextColor(KraftKit.inkSecondary(context)) }
    private val rows = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }
    private var generation = 0

    init {
        requestWindowFeature(Window.FEATURE_NO_TITLE)
        setOwnerActivity(activity)
        val d = KraftKit.dp(context, 1)
        setContentView(LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            background = KraftKit.modalSurface(context, seed = 353L)
            setPadding(d * 18, d * 14, d * 18, d * 14)
            addView(TextView(context).apply {
                text = "搜索已读箱子"
                textSize = 18f
                typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
                setTextColor(KraftKit.ink(context))
            })
            addView(KraftKit.giltRule(context), LinearLayout.LayoutParams(-1, d * 2).apply { topMargin = d * 6; bottomMargin = d * 8 })
            addView(input)
            addView(button("搜索") { search(0) }, LinearLayout.LayoutParams(-1, -2).apply { topMargin = d * 6; bottomMargin = d * 6 })
            addView(summary)
            addView(KraftKit.scrollView(context).apply { addView(rows) }, LinearLayout.LayoutParams(-1, 0, 1f))
            addView(button("关闭") { dismiss() }, LinearLayout.LayoutParams(-1, -2).apply { topMargin = d * 8 })
        })
    }

    override fun onStart() {
        super.onStart()
        val display = context.resources.displayMetrics
        KraftDialog.styleWindow(context, this, widthFraction = 0.84f, maxWidthDp = 560, height = (display.heightPixels * .82f).toInt())
    }

    override fun dismiss() { ++generation; super.dismiss() }

    private fun button(title: String, action: () -> Unit) =
        KraftDialog.button(context, title, primary = false, onClick = action)

    private fun search(offset: Int) {
        val request = JSONObject().put("session", session).put("query", input.text.toString().trim()).put("offset", offset)
        val expected = ++generation
        worker.execute {
            try {
                val result = FeatureRegistry.action("chestPager", "search", request)
                main.post {
                    if (expected == generation && isShowing) render(result, offset == 0)
                }
            } catch (error: NativeFailure) {
                main.post { if (expected == generation && isShowing) summary.text = error.message }
            }
        }
    }

    private fun render(result: JSONObject, clear: Boolean) {
        if (clear) rows.removeAllViews()
        else rows.removeViewAt(rows.childCount - 1)
        summary.text = "${result.getInt("total")} 组匹配"
        val groups = result.getJSONArray("groups")
        for (index in 0 until groups.length()) {
            val group = groups.getJSONObject(index)
            val sources = group.getJSONArray("sources")
            val first = sources.getJSONObject(0)
            rows.addView(LinearLayout(context).apply {
                orientation = LinearLayout.VERTICAL
                addView(TextView(context).apply { text = "${group.getString("name")} ×${group.getLong("count")}" })
                addView(button("定位来源") { showSources(group) })
                addView(button("取货") {
                    dismiss()
                    fetch(JSONObject().put("session", session).put("revision", result.getString("revision"))
                        .put("page", first.getInt("page")).put("slot", first.getInt("slot"))
                        .put("count", group.getLong("count")).put("all", true).put("cross", false))
                })
            })
        }
        if (!result.isNull("next")) rows.addView(button("显示更多") { search(result.getInt("next")) })
    }

    private fun showSources(group: JSONObject) {
        val sources = group.getJSONArray("sources")
        val labels = Array(sources.length()) { index ->
            val source = sources.getJSONObject(index)
            "箱 ${source.getInt("page") + 1} · 格 ${source.getInt("slot") + 1} · ×${source.getInt("count") }"
        }
        KraftDialog.items(context, group.getString("name"), labels, onSelected = { index ->
            locate(sources.getJSONObject(index).getInt("page"))
            dismiss()
        }).show()
    }
}
