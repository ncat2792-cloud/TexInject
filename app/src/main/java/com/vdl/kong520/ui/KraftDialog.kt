package com.vdl.kong520.ui

import android.app.Dialog
import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.Window
import android.view.WindowManager
import android.widget.LinearLayout
import android.widget.TextView
import kotlin.math.min

/** Unified vintage deckled kraft modal dialog replacing stock Android AlertDialog and raw Buttons. */
internal object KraftDialog {
    data class Action(
        val label: String,
        val primary: Boolean = false,
        val autoDismiss: Boolean = true,
        val onClick: (Dialog, TextView) -> Unit = { _, _ -> }
    )

    fun button(context: Context, label: String, primary: Boolean = false, onClick: (() -> Unit)? = null): TextView =
        TextView(context).apply {
            text = label
            textSize = 13f
            gravity = Gravity.CENTER
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(if (primary) KraftKit.onVermilion(context) else KraftKit.ink(context))
            background = if (primary) KraftKit.primaryButton(context) else KraftKit.secondaryButton(context)
            val padH = KraftKit.dp(context, 14)
            val padV = KraftKit.dp(context, 8)
            setPadding(padH, padV, padH, padV)
            KraftKit.bindPressFeedback(this)
            if (onClick != null) setOnClickListener { onClick() }
        }

    fun build(
        context: Context,
        title: String,
        body: View,
        actions: List<Action> = emptyList(),
        cancelable: Boolean = true,
        onCancel: (() -> Unit)? = null,
        onShow: ((Dialog) -> Unit)? = null,
        widthFraction: Float = 0.86f,
        maxWidthDp: Int = 460
    ): Dialog {
        val d = KraftKit.dp(context, 1)
        val modal = Dialog(context).apply {
            requestWindowFeature(Window.FEATURE_NO_TITLE)
            setCancelable(cancelable)
            setCanceledOnTouchOutside(cancelable)
            if (onCancel != null) setOnCancelListener { onCancel() }
        }
        val root = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            background = KraftKit.modalSurface(context)
            setPadding(d * 20, d * 16, d * 20, d * 14)
        }
        if (title.isNotEmpty()) {
            root.addView(TextView(context).apply {
                text = title
                textSize = 17f
                typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
                setTextColor(KraftKit.ink(context))
            })
            root.addView(KraftKit.giltRule(context), LinearLayout.LayoutParams(MATCH_PARENT, d * 2).apply {
                topMargin = d * 8
                bottomMargin = d * 10
            })
        }
        root.addView(body, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
        if (actions.isNotEmpty()) {
            val footer = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.END or Gravity.CENTER_VERTICAL
            }
            actions.forEachIndexed { index, action ->
                val btn = button(context, action.label, primary = action.primary)
                btn.setOnClickListener {
                    action.onClick(modal, btn)
                    if (action.autoDismiss && modal.isShowing) modal.dismiss()
                }
                footer.addView(btn, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply {
                    if (index > 0) leftMargin = d * 8
                })
            }
            root.addView(footer, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = d * 12 })
        }
        modal.setContentView(root)
        modal.setOnShowListener {
            styleWindow(context, modal, widthFraction, maxWidthDp)
            onShow?.invoke(modal)
        }
        return modal
    }

    fun message(
        context: Context,
        title: String,
        message: String,
        positive: String = "确定",
        onPositive: (() -> Unit)? = null,
        negative: String? = null,
        onNegative: (() -> Unit)? = null,
        onCancel: (() -> Unit)? = null
    ): Dialog {
        val text = TextView(context).apply {
            text = message
            textSize = 13f
            setTextColor(KraftKit.inkSecondary(context))
            setLineSpacing(KraftKit.dp(context, 3).toFloat(), 1f)
        }
        val scroll = KraftKit.scrollView(context).apply { addView(text) }
        val actions = mutableListOf<Action>()
        if (negative != null) actions += Action(negative, primary = false) { _, _ -> onNegative?.invoke() }
        actions += Action(positive, primary = true) { _, _ -> onPositive?.invoke() }
        return build(context, title, scroll, actions, onCancel = onCancel)
    }

    fun items(
        context: Context,
        title: String,
        items: Array<String>,
        onSelected: (Int) -> Unit,
        negative: String? = "取消",
        onCancel: (() -> Unit)? = null
    ): Dialog {
        val d = KraftKit.dp(context, 1)
        val list = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }
        lateinit var modal: Dialog
        items.forEachIndexed { index, label ->
            val row = button(context, label, primary = false) {
                modal.dismiss()
                onSelected(index)
            }.apply {
                gravity = Gravity.START or Gravity.CENTER_VERTICAL
                setPadding(d * 12, d * 10, d * 12, d * 10)
            }
            list.addView(row, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply {
                if (index > 0) topMargin = d * 6
            })
        }
        val actions = if (negative != null) listOf(Action(negative, primary = false)) else emptyList()
        modal = build(context, title, KraftKit.scrollView(context).apply { addView(list) }, actions, onCancel = onCancel)
        return modal
    }

    fun styleWindow(context: Context, dialog: Dialog, widthFraction: Float = 0.88f, maxWidthDp: Int = 520, height: Int = WRAP_CONTENT) {
        dialog.window?.apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            setDimAmount(0.36f)
            addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND)
            setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_PAN)
            val dm = context.resources.displayMetrics
            val width = min(KraftKit.dp(context, maxWidthDp), (dm.widthPixels * widthFraction).toInt())
            setLayout(width, height)
            setGravity(Gravity.CENTER)
        }
    }
}
