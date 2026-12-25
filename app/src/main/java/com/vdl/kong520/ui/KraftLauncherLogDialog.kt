package com.vdl.kong520.ui

import android.app.Activity
import android.app.Dialog
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.Window
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** Modal journal displaying structured module and native host startup logs. */
internal class KraftLauncherLogDialog(private val activity: Activity) {
    private val context: Context = activity
    private var dialog: Dialog? = null
    private var errorsOnly = false
    private var listView: LinearLayout? = null
    private var scrollView: ScrollView? = null
    private var filterButton: TextView? = null
    private val listener: () -> Unit = { renderRows() }
    private val timeFormat = SimpleDateFormat("HH:mm:ss", Locale.US)

    fun isShowing(): Boolean = dialog?.isShowing == true

    fun show() {
        if (isShowing()) {
            renderRows()
            return
        }
        val d = dp(1)
        val root = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            background = KraftSurface(context, KraftSurface.Role.CARD, deckled = true, fillAlpha = 250, seed = 409)
            setPadding(d * 18, d * 14, d * 18, d * 14)
        }
        val header = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        header.addView(TextView(context).apply {
            text = "启动手账 · 运行日志"
            textSize = 16f
            typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
            setTextColor(KraftKit.ink(context))
        }, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))

        val filter = actionChip("仅看异常") {
            errorsOnly = !errorsOnly
            filterButton?.text = if (errorsOnly) "显示全部" else "仅看异常"
            renderRows()
        }
        filterButton = filter
        header.addView(filter)
        header.addView(actionChip("复制日志") { copyLogs() }.apply {
            (layoutParams as? LinearLayout.LayoutParams)?.leftMargin = d * 6
        }, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { leftMargin = d * 6 })
        header.addView(actionChip("关闭", primary = true) { dismiss() },
            LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { leftMargin = d * 6 })
        root.addView(header)
        root.addView(KraftKit.giltRule(context), LinearLayout.LayoutParams(MATCH_PARENT, d * 2).apply {
            topMargin = d * 8
            bottomMargin = d * 8
        })

        val rows = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(d * 10, d * 8, d * 10, d * 8)
        }
        val scroll = KraftKit.scrollView(context).apply {
            background = KraftSurface(context, KraftSurface.Role.SLOT, deckled = false, fillAlpha = 245, seed = 419)
            addView(rows, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        }
        listView = rows
        scrollView = scroll
        root.addView(scroll, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))

        val modal = Dialog(context).apply {
            requestWindowFeature(Window.FEATURE_NO_TITLE)
            setContentView(root)
            setCanceledOnTouchOutside(true)
            setOnDismissListener {
                StartupLogStore.removeListener(listener)
                dialog = null
                listView = null
                scrollView = null
                filterButton = null
            }
        }
        dialog = modal
        StartupLogStore.addListener(listener)
        StartupLogStore.ingestNativeLogs()
        renderRows()
        modal.show()
        modal.window?.apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            val dm = context.resources.displayMetrics
            setLayout((dm.widthPixels * 0.86f).toInt(), (dm.heightPixels * 0.82f).toInt())
        }
    }

    fun dismiss() {
        dialog?.dismiss()
        dialog = null
    }

    private fun renderRows() {
        val container = listView ?: return
        container.removeAllViews()
        val entries = StartupLogStore.snapshot().filter { !errorsOnly || it.error }
        if (entries.isEmpty()) {
            container.addView(TextView(context).apply {
                text = if (errorsOnly) "当前无异常记录" else "尚无启动日志"
                textSize = 12f
                setTextColor(KraftKit.inkMuted(context))
                setPadding(dp(4), dp(8), dp(4), dp(8))
            })
            return
        }
        val padY = dp(3)
        for (entry in entries) {
            val stamp = timeFormat.format(Date(entry.timestampMs))
            val tag = if (entry.error) "ERR" else "INF"
            container.addView(TextView(context).apply {
                text = "[$stamp] [$tag/${entry.source}] ${entry.message}"
                textSize = 11.5f
                typeface = Typeface.MONOSPACE
                setTextColor(if (entry.error) KraftKit.vermilion(context) else KraftKit.ink(context))
                setPadding(0, padY, 0, padY)
            })
        }
        scrollView?.post { scrollView?.fullScroll(View.FOCUS_DOWN) }
    }

    private fun copyLogs() {
        val content = StartupLogStore.formatForClipboard(errorsOnly)
        if (content.isEmpty()) {
            KraftToast.show(activity, "暂无可复制日志")
            return
        }
        val manager = context.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
        manager.setPrimaryClip(ClipData.newPlainText("InfiniteTextureLogs", content))
        KraftToast.show(activity, "启动日志已复制到剪贴板")
    }

    private fun actionChip(label: String, primary: Boolean = false, onClick: () -> Unit): TextView =
        TextView(context).apply {
            text = label
            textSize = 11.5f
            gravity = Gravity.CENTER
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(if (primary) KraftKit.onVermilion(context) else KraftKit.ink(context))
            background = if (primary) KraftKit.primaryButton(context) else KraftKit.secondaryButton(context)
            setPadding(dp(10), dp(5), dp(10), dp(5))
            KraftKit.bindPressFeedback(this)
            setOnClickListener { onClick() }
        }

    private fun dp(value: Int): Int = KraftKit.dp(context, value)
}
