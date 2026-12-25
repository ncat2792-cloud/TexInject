package com.vdl.kong520.web

import android.app.Activity
import android.text.InputType
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.webkit.JsPromptResult
import android.webkit.JsResult
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.ui.KraftDialog
import com.vdl.kong520.ui.KraftKit

/** Kraft replacements for WebView's platform alert / confirm / prompt / beforeunload dialogs. */
internal object KraftJsDialogs {
    fun alert(activity: Activity, message: String, result: JsResult) {
        KraftDialog.message(activity, "网页提示", message,
            onPositive = { result.confirm() }, onCancel = { result.confirm() }).show()
    }

    fun confirm(activity: Activity, title: String, message: String, result: JsResult) {
        KraftDialog.message(activity, title, message,
            onPositive = { result.confirm() },
            negative = "取消", onNegative = { result.cancel() },
            onCancel = { result.cancel() }).show()
    }

    fun prompt(activity: Activity, message: String, defaultValue: String?, result: JsPromptResult) {
        val gap = KraftKit.dp(activity, 8)
        val field = EditText(activity).apply {
            inputType = InputType.TYPE_CLASS_TEXT
            setSingleLine(true)
            textSize = 13f
            setTextColor(KraftKit.ink(activity))
            KraftKit.styleInput(this)
            val padH = KraftKit.dp(activity, 10)
            val padV = KraftKit.dp(activity, 7)
            setPadding(padH, padV, padH, padV)
            if (defaultValue != null) setText(defaultValue)
        }
        val body = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            addView(TextView(activity).apply {
                text = message
                textSize = 13f
                setTextColor(KraftKit.inkSecondary(activity))
            })
            addView(field, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = gap })
        }
        val actions = listOf(
            KraftDialog.Action("取消", primary = false) { _, _ -> result.cancel() },
            KraftDialog.Action("确定", primary = true) { _, _ -> result.confirm(field.text.toString()) }
        )
        KraftDialog.build(activity, "网页输入", body, actions, onCancel = { result.cancel() }).show()
    }
}
