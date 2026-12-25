package com.vdl.kong520.ui

import android.annotation.SuppressLint
import android.app.Activity
import android.content.Context
import android.graphics.Color
import android.graphics.drawable.ColorDrawable
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.ViewConfiguration
import android.widget.LinearLayout
import android.widget.PopupWindow
import android.widget.TextView
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.nativeData
import java.util.concurrent.Executor
import kotlin.math.abs

internal class ScriptsQuickWindow(
    private val activity: Activity,
    private val worker: Executor,
    private val command: (String, String) -> Unit
) {
    private val ui: Context = KraftScale.context(activity)
    private val main = Handler(Looper.getMainLooper())
    private val decor = activity.window.decorView
    private var chip: PopupWindow? = null
    private var sheet: PopupWindow? = null
    private var closed = false
    private var x = dp(12)
    private var y = dp(88)

    @SuppressLint("ClickableViewAccessibility")
    fun show() {
        decor.post {
            if (closed) return@post
            val button = TextView(ui).apply {
                text = "脚本"
                textSize = 14f
                gravity = Gravity.CENTER
                minWidth = dp(56)
                minHeight = dp(42)
                contentDescription = "脚本快捷开关，拖动可移动"
                setOnClickListener { if (sheet == null) showList(this) else sheet!!.dismiss() }
            }
            ModuleAppearance.observe(button) {
                button.setTextColor(KraftSurface.title(ui))
                button.background = KraftSurface(ui, KraftSurface.Role.CARD)
            }
            val window = popup(button, -2, -2)
            val slop = ViewConfiguration.get(ui).scaledTouchSlop
            var downX = 0f
            var downY = 0f
            var startX = 0
            var startY = 0
            var dragging = false
            button.setOnTouchListener { view, event ->
                when (event.actionMasked) {
                    MotionEvent.ACTION_DOWN -> {
                        downX = event.rawX
                        downY = event.rawY
                        startX = x
                        startY = y
                        dragging = false
                    }
                    MotionEvent.ACTION_MOVE -> {
                        val dx = (event.rawX - downX).toInt()
                        val dy = (event.rawY - downY).toInt()
                        if (!dragging && maxOf(abs(dx), abs(dy)) > slop) {
                            dragging = true
                            sheet?.dismiss()
                        }
                        if (dragging) {
                            x = (startX - dx).coerceIn(0, (decor.width - view.width).coerceAtLeast(0))
                            y = (startY + dy).coerceIn(0, (decor.height - view.height).coerceAtLeast(0))
                            window.update(x, y, -1, -1)
                        }
                    }
                    MotionEvent.ACTION_UP -> if (!dragging) view.performClick()
                }
                true
            }
            chip = window
            window.showAtLocation(decor, Gravity.TOP or Gravity.RIGHT, x, y)
        }
    }

    private fun showList(anchor: View) {
        val content = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(12), dp(8), dp(12), dp(8))
            background = KraftSurface(ui, KraftSurface.Role.SHEET)
        }
        val rows = LinearLayout(ui).apply { orientation = LinearLayout.VERTICAL }
        val status = TextView(ui).apply { setTextColor(KraftSurface.title(ui)) }
        content.addView(KraftKit.scrollView(ui).apply { addView(rows) },
            LinearLayout.LayoutParams(-1, minOf(dp(210), decor.height / 2)))
        content.addView(status)
        val window = popup(content, minOf(dp(290), decor.width - dp(24)), -2)
        window.isOutsideTouchable = true
        var previous = ""
        val refresh = object : Runnable {
            override fun run() {
                worker.execute {
                    val result = try { Result.success(nativeData(Native.query("scripts", "status"))) }
                        catch (error: NativeFailure) { Result.failure(error) }
                    main.post {
                        if (sheet !== window) return@post
                        result.fold({ snapshot ->
                            val scripts = snapshot.getJSONArray("scripts")
                            status.text = if (scripts.length() == 0) "请先在本地脚本中导入脚本" else ""
                            val current = scripts.toString()
                            if (previous != current) {
                                previous = current
                                rows.removeAllViews()
                                repeat(scripts.length()) { index ->
                                    val script = scripts.getJSONObject(index)
                                    val name = script.getString("name")
                                    val phase = script.getString("state")
                                    val active = phase == "running"
                                    val row = LinearLayout(ui).apply { gravity = Gravity.CENTER_VERTICAL }
                                    row.addView(TextView(ui).apply {
                                        text = name
                                        maxLines = 2
                                        setTextColor(KraftSurface.title(ui))
                                    }, LinearLayout.LayoutParams(0, -2, 1f))
                                    row.addView(KraftDialog.button(
                                        ui,
                                        if (phase == "stopping") "停止中" else if (active) "停止" else "运行",
                                        primary = active
                                    ) {
                                        command(if (active) "stop" else "start", name)
                                    }.apply {
                                        isEnabled = phase != "stopping"
                                        contentDescription = "$text $name"
                                    }, LinearLayout.LayoutParams(-2, -2).apply { leftMargin = dp(6) })
                                    rows.addView(row)
                                }
                            }
                        }, { status.text = it.message ?: "脚本状态读取失败" })
                        main.postDelayed(this, 500)
                    }
                }
            }
        }
        window.setOnDismissListener {
            main.removeCallbacks(refresh)
            sheet = null
        }
        sheet = window
        window.showAsDropDown(anchor, 0, dp(8), Gravity.RIGHT)
        main.post(refresh)
    }

    private fun popup(content: View, width: Int, height: Int) = PopupWindow(content, width, height, false).apply {
        setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
        elevation = dp(6).toFloat()
        isClippingEnabled = true
    }

    private fun dp(value: Int) = (value * ui.resources.displayMetrics.density).toInt()

    fun close() {
        closed = true
        sheet?.dismiss()
        chip?.dismiss()
        main.removeCallbacksAndMessages(null)
    }
}
