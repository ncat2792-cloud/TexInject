package com.vdl.kong520.ui

import android.app.Activity
import android.content.Context
import android.app.Dialog
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.view.Gravity
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.Window
import android.view.WindowManager
import android.widget.LinearLayout
import android.widget.TextView
import kotlin.math.min

/** 2×2 vintage kraft building-tools launcher matching legacy BuildingToolsPanelPopup. */
internal class BuildingToolsPopup(
    private val activity: Activity,
    private val openImport: () -> Unit,
    private val openPixelArt: () -> Unit,
    private val openExport: () -> Unit,
    private val openProjection: () -> Unit,
    private val openMusic: () -> Unit
) {
    private val ui: Context = KraftScale.context(activity)
    fun open(): Dialog {
        val d = KraftKit.dp(ui, 1)
        val modal = Dialog(ui).apply {
            requestWindowFeature(Window.FEATURE_NO_TITLE)
            setOwnerActivity(activity)
            setCanceledOnTouchOutside(true)
        }
        val root = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            background = KraftKit.modalSurface(ui, seed = 433L)
            setPadding(d * 18, d * 14, d * 18, d * 14)
        }
        val header = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            addView(LinearLayout(ui).apply {
                orientation = LinearLayout.VERTICAL
                addView(TextView(ui).apply {
                    text = "建筑工坊 · files/netease/"
                    textSize = 10f
                    typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                    setTextColor(KraftKit.vermilion(ui))
                })
                addView(TextView(ui).apply {
                    text = "建筑工具"
                    textSize = 17.5f
                    typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
                    setTextColor(KraftKit.ink(ui))
                })
            }, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
            addView(TextView(ui).apply {
                text = "×"
                textSize = 17f
                gravity = Gravity.CENTER
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                setTextColor(KraftKit.ink(ui))
                background = KraftKit.secondaryButton(ui)
                KraftKit.bindPressFeedback(this)
                setOnClickListener { modal.dismiss() }
            }, LinearLayout.LayoutParams(d * 30, d * 30))
        }
        root.addView(header)
        root.addView(KraftKit.giltRule(ui), LinearLayout.LayoutParams(MATCH_PARENT, d * 2).apply {
            topMargin = d * 7
            bottomMargin = d * 10
        })

        fun card(badge: String, title: String, desc: String, action: () -> Unit): LinearLayout =
            LinearLayout(ui).apply {
                orientation = LinearLayout.VERTICAL
                background = KraftKit.secondaryButton(ui, radiusDp = 3f)
                setPadding(d * 12, d * 10, d * 12, d * 10)
                KraftKit.bindPressFeedback(this)
                setOnClickListener {
                    modal.dismiss()
                    action()
                }
                addView(TextView(ui).apply {
                    text = badge
                    textSize = 9.5f
                    typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                    setTextColor(KraftKit.vermilion(ui))
                    background = KraftKit.badgeStamp(ui)
                    setPadding(d * 5, d * 1, d * 5, d * 1)
                }, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
                addView(TextView(ui).apply {
                    text = title
                    textSize = 14.5f
                    typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
                    setTextColor(KraftKit.ink(ui))
                    setPadding(0, d * 5, 0, d * 2)
                })
                addView(TextView(ui).apply {
                    text = desc
                    textSize = 11f
                    setTextColor(KraftKit.inkSecondary(ui))
                    setLineSpacing(d * 2f, 1f)
                })
            }

        val row1 = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            addView(card("01 · 导入", "建筑导入", "从 files/netease/ 载入结构并自动施工", openImport),
                LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
            addView(card("02 · 像素画", "像素画导入", "转换 PNG/JPG 为方块像素画与 IBuild", openPixelArt),
                LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginStart = d * 8 })
        }
        val row2 = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            addView(card("03 · 导出", "建筑导出", "框选游戏区域导出到 files/netease/", openExport),
                LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
            addView(card("04 · 投影", "建筑投影", "在世界中渲染半透明建筑投影与分层预览", openProjection),
                LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginStart = d * 8 })
        }
        root.addView(row1, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        root.addView(row2, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = d * 8 })
        root.addView(card("05 · 音乐", "命令音乐", "从 files/netease/ 读取 MIDI 并播放或导出命令布局", openMusic),
            LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = d * 8 })

        modal.setContentView(root)
        modal.setOnShowListener {
            modal.window?.apply {
                setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
                setDimAmount(0.42f)
                addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND)
                val dm = ui.resources.displayMetrics
                setLayout(min(d * 560, (dm.widthPixels * 0.90f).toInt()), WRAP_CONTENT)
                setGravity(Gravity.CENTER)
            }
        }
        return modal
    }
}
