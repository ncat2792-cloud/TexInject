package com.vdl.kong520.ui

import android.app.Activity
import android.app.Dialog
import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.net.Uri
import android.text.InputType
import android.text.TextUtils
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.Window
import android.view.WindowManager
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import com.vdl.kong520.feature.FeatureRegistry
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.util.Locale
import java.util.concurrent.Executor
import kotlin.math.min

/** Shared vintage kraft two-pane workspace shell and JNI building I/O helpers. */
internal object BuildPanelKit {
    data class Workspace(
        val dialog: Dialog,
        val badge: TextView,
        val leftColumn: LinearLayout,
        val rightColumn: LinearLayout,
        val footer: LinearLayout
    )

    data class XyzFields(
        val container: LinearLayout,
        val x: EditText,
        val y: EditText,
        val z: EditText,
        val fillButton: TextView
    ) {
        fun set(pos: PlayerBlockPos) {
            x.setText(pos.x.toString())
            y.setText(pos.y.toString())
            z.setText(pos.z.toString())
        }

        fun readOrNull(): PlayerBlockPos? {
            val vx = x.text.toString().trim().toIntOrNull() ?: return null
            val vy = y.text.toString().trim().toIntOrNull() ?: return null
            val vz = z.text.toString().trim().toIntOrNull() ?: return null
            return PlayerBlockPos(vx, vy, vz)
        }
    }

    fun createWorkspace(
        activity: Activity,
        eyebrow: String,
        title: String,
        subtitle: String,
        seed: Long,
        onShow: () -> Unit = {},
        onDismiss: () -> Unit = {}
    ): Workspace {
        val ui = KraftScale.context(activity)
        val d = KraftKit.dp(ui, 1)
        val dm = ui.resources.displayMetrics
        val wide = dm.widthPixels >= d * 540 && dm.widthPixels > dm.heightPixels
        val modal = Dialog(ui).apply {
            requestWindowFeature(Window.FEATURE_NO_TITLE)
            setOwnerActivity(activity)
            setCanceledOnTouchOutside(true)
        }
        val root = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            background = KraftKit.modalSurface(ui, seed = seed)
            setPadding(d * 18, d * 14, d * 18, d * 12)
        }
        val badge = TextView(ui).apply {
            text = "files/netease/"
            textSize = 10f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.vermilion(ui))
            background = KraftKit.badgeStamp(ui)
            setPadding(d * 7, d * 3, d * 7, d * 3)
            setSingleLine(true)
        }
        val closeButton = TextView(ui).apply {
            text = "×"
            textSize = 17f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            gravity = Gravity.CENTER
            setTextColor(KraftKit.ink(ui))
            background = KraftKit.secondaryButton(ui)
            KraftKit.bindPressFeedback(this)
            setOnClickListener { modal.dismiss() }
        }
        val titleBlock = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            addView(TextView(ui).apply {
                text = eyebrow
                textSize = 10f
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                setTextColor(KraftKit.vermilion(ui))
            })
            addView(TextView(ui).apply {
                text = title
                textSize = 17.5f
                typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
                setTextColor(KraftKit.ink(ui))
                maxLines = 1
                ellipsize = TextUtils.TruncateAt.END
            })
            addView(TextView(ui).apply {
                text = subtitle
                textSize = 11f
                setTextColor(KraftKit.inkSecondary(ui))
                maxLines = 1
                ellipsize = TextUtils.TruncateAt.END
            })
        }
        val header = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            addView(titleBlock, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginEnd = d * 8 })
            addView(badge, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { marginEnd = d * 6 })
            addView(closeButton, LinearLayout.LayoutParams(d * 30, d * 30))
        }
        root.addView(header)
        root.addView(KraftKit.giltRule(ui), LinearLayout.LayoutParams(MATCH_PARENT, d * 2).apply {
            topMargin = d * 7
            bottomMargin = d * 8
        })

        val leftColumn = LinearLayout(ui).apply { orientation = LinearLayout.VERTICAL }
        val rightColumn = LinearLayout(ui).apply { orientation = LinearLayout.VERTICAL }
        if (wide) {
            val body = LinearLayout(ui).apply {
                orientation = LinearLayout.HORIZONTAL
                isBaselineAligned = false
                addView(scrollPane(ui, leftColumn), LinearLayout.LayoutParams(0, MATCH_PARENT, 1f))
                addView(scrollPane(ui, rightColumn), LinearLayout.LayoutParams(0, MATCH_PARENT, 1f).apply {
                    marginStart = d * 12
                })
            }
            root.addView(body, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
        } else {
            val stacked = LinearLayout(ui).apply {
                orientation = LinearLayout.VERTICAL
                addView(leftColumn, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
                addView(rightColumn, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = d * 8 })
            }
            root.addView(scrollPane(ui, stacked), LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
        }

        root.addView(View(ui).apply { setBackgroundColor(KraftSurface.divider(ui)); alpha = 0.7f },
            LinearLayout.LayoutParams(MATCH_PARENT, d.coerceAtLeast(1)).apply { topMargin = d * 8; bottomMargin = d * 8 })
        val footer = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.END or Gravity.CENTER_VERTICAL
        }
        root.addView(footer, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        modal.setContentView(root)
        modal.setOnShowListener {
            modal.window?.apply {
                setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
                setDimAmount(0.42f)
                addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND)
                setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_PAN)
                val maxW = min(d * 940, (dm.widthPixels * 0.94f).toInt())
                val maxH = min(d * 610, (dm.heightPixels * 0.90f).toInt())
                setLayout(maxW, maxH)
                setGravity(Gravity.CENTER)
            }
            onShow()
        }
        modal.setOnDismissListener { onDismiss() }
        return Workspace(modal, badge, leftColumn, rightColumn, footer)
    }

    fun sectionCard(context: Context, indexLabel: String, title: String, recessed: Boolean = false): LinearLayout {
        val d = KraftKit.dp(context, 1)
        val role = if (recessed) KraftSurface.Role.SLOT else KraftSurface.Role.CARD
        return LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            background = KraftSurface(context, role, deckled = false, fillAlpha = 250, seed = 401L + title.hashCode(),
                cornerRadiusDp = 3f, strokeColor = KraftKit.softOutline(context), strokeWidthDp = 0.9f)
            setPadding(d * 11, d * 9, d * 11, d * 10)
            addView(LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                addView(TextView(context).apply {
                    text = indexLabel
                    textSize = 9.5f
                    typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                    setTextColor(KraftKit.vermilion(context))
                    background = KraftKit.badgeStamp(context)
                    setPadding(d * 5, d * 1, d * 5, d * 1)
                })
                addView(TextView(context).apply {
                    text = title
                    textSize = 13f
                    typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                    setTextColor(KraftKit.ink(context))
                    setPadding(d * 6, 0, 0, 0)
                })
            }, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { bottomMargin = d * 6 })
        }
    }

    fun inputField(context: Context, hintText: String, initial: String = "", numeric: Boolean = false, signed: Boolean = true): EditText {
        val d = KraftKit.dp(context, 1)
        return EditText(context).apply {
            hint = hintText
            setSingleLine(true)
            textSize = 12.5f
            inputType = when {
                numeric && signed -> InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_SIGNED
                numeric -> InputType.TYPE_CLASS_NUMBER
                else -> InputType.TYPE_CLASS_TEXT
            }
            setTextColor(KraftKit.ink(context))
            setHintTextColor(KraftKit.inkMuted(context))
            KraftKit.styleInput(this)
            setPadding(d * 9, d * 6, d * 9, d * 6)
            if (initial.isNotEmpty()) setText(initial)
        }
    }

    fun xyzFields(context: Context, initialX: Int = 0, initialY: Int = 64, initialZ: Int = 0,
        buttonLabel: String = "使用玩家当前位置", onFillPlayer: () -> Unit): XyzFields {
        val d = KraftKit.dp(context, 1)
        val x = inputField(context, "X", initialX.toString(), numeric = true, signed = true)
        val y = inputField(context, "Y", initialY.toString(), numeric = true, signed = true)
        val z = inputField(context, "Z", initialZ.toString(), numeric = true, signed = true)
        val row = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            listOf("X" to x, "Y" to y, "Z" to z).forEachIndexed { idx, (axis, edit) ->
                val cell = LinearLayout(context).apply {
                    orientation = LinearLayout.VERTICAL
                    addView(TextView(context).apply {
                        text = axis
                        textSize = 10f
                        setTextColor(KraftKit.inkMuted(context))
                        setPadding(d * 2, 0, 0, d * 2)
                    })
                    addView(edit, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
                }
                addView(cell, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply {
                    if (idx > 0) marginStart = d * 6
                })
            }
        }
        val fill = compactButton(context, buttonLabel, primary = false, onClick = onFillPlayer)
        val container = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            addView(row, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
            addView(fill, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = d * 6 })
        }
        return XyzFields(container, x, y, z, fill)
    }

    fun choiceBar(context: Context, labels: List<String>, initialIndex: Int, onSelected: (Int) -> Unit): Pair<LinearLayout, (Int) -> Unit> {
        val d = KraftKit.dp(context, 1)
        val views = mutableListOf<TextView>()
        val row = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL }
        fun style(active: Int) {
            views.forEachIndexed { index, view ->
                val selected = index == active
                view.background = if (selected) KraftKit.primaryButton(context) else KraftKit.secondaryButton(context)
                view.setTextColor(if (selected) KraftKit.onVermilion(context) else KraftKit.ink(context))
            }
        }
        labels.forEachIndexed { index, label ->
            val btn = TextView(context).apply {
                text = label
                textSize = 11f
                gravity = Gravity.CENTER
                setSingleLine(true)
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                setPadding(d * 6, d * 6, d * 6, d * 6)
                KraftKit.bindPressFeedback(this)
                setOnClickListener { style(index); onSelected(index) }
            }
            views += btn
            row.addView(btn, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply {
                if (index > 0) marginStart = d * 4
            })
        }
        style(initialIndex)
        return row to ::style
    }

    fun compactButton(context: Context, label: String, primary: Boolean = false, onClick: () -> Unit): TextView {
        val d = KraftKit.dp(context, 1)
        return KraftDialog.button(context, label, primary = primary, onClick = onClick).apply {
            textSize = 11.5f
            setPadding(d * 10, d * 6, d * 10, d * 6)
            setSingleLine(true)
        }
    }

    fun footerButton(context: Context, label: String, primary: Boolean = false, onClick: () -> Unit): TextView {
        val d = KraftKit.dp(context, 1)
        return KraftDialog.button(context, label, primary = primary, onClick = onClick).apply {
            textSize = 12f
            setPadding(d * 12, d * 7, d * 12, d * 7)
            setSingleLine(true)
        }
    }

    fun addSpacer(parent: LinearLayout, view: View, topDp: Int = 8) {
        parent.addView(view, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply {
            topMargin = KraftKit.dp(parent.context, topDp)
        })
    }

    fun loadBuildingFile(activity: Activity, file: File, syncTextures: Boolean = false): JSONObject {
        val formats = FeatureRegistry.query("building", "formats")
        val extension = file.extension.lowercase(Locale.ROOT)
        validateBuildingExtension(formats, extension)
        val length = file.length()
        if (length <= 0L) throw IOException("文件为空")
        if (length > formats.getLong("maximumBytes")) throw IOException("文件超过长度限制")
        val args = JSONObject()
            .put("path", file.absolutePath)
            .put("format", extension)
            .put("name", file.name)
        FeatureRegistry.action("building", "loadFile", args)
        if (syncTextures) ProjectionTextures.sync(activity)
        return FeatureRegistry.query("building")
    }

    fun loadBuildingUri(activity: Activity, uri: Uri, syncTextures: Boolean = false): JSONObject {
        val formats = FeatureRegistry.query("building", "formats")
        val name = NeteaseFileDirectory.displayName(activity, uri)
        val extension = name.substringAfterLast('.', "").lowercase(Locale.ROOT)
        validateBuildingExtension(formats, extension)
        val tempFile = NeteaseFileDirectory.copyUriToTempFile(activity, uri, formats.getLong("maximumBytes"), "building-")
        try {
            val args = JSONObject()
                .put("path", tempFile.absolutePath)
                .put("format", extension)
                .put("name", name)
            FeatureRegistry.action("building", "loadFile", args)
        } finally {
            tempFile.delete()
        }
        if (syncTextures) ProjectionTextures.sync(activity)
        return FeatureRegistry.query("building")
    }

    fun showMaterialsDialog(activity: Activity, worker: Executor, onError: (String) -> Unit) {
        BuildProjectionMaterialsDialog.show(activity, worker, onError)
    }

    fun describeDocument(state: JSONObject): String {
        if (!state.optBoolean("ready", false)) return "尚未载入建筑文件\n点击左侧“选择 files/netease/ 文件”加载结构。"
        val minimum = state.getJSONArray("minimum")
        val maximum = state.getJSONArray("maximum")
        val dims = (0..2).joinToString(" × ") { (maximum.getLong(it) - minimum.getLong(it) + 1).toString() }
        val origin = state.getJSONArray("origin")
        val anchor = "${origin.getInt(0)}, ${origin.getInt(1)}, ${origin.getInt(2)}"
        val texTag = if (state.optBoolean("texturesReady", false)) "真实方块材质" else "基础材质"
        val proj = if (state.optBoolean("projecting", false)) {
            val matched = state.optLong("matchedBlocks", 0L)
            val wrong = state.optLong("wrongBlocks", 0L)
            "投影开启（锚点 $anchor · $texTag）\n核对：已正确 $matched · 放错标红 $wrong"
        } else {
            "投影关闭（$texTag）"
        }
        val subchunks = state.optLong("subchunkCount", 0L)
        val chunkTag = if (subchunks > 0L) "（分块 $subchunks）" else ""
        return "文件：${state.getString("name")} (${state.getString("format").uppercase(Locale.ROOT)})\n" +
            "尺寸：$dims · 共 ${state.getString("totalBlocks")} 个方块$chunkTag\n" +
            "映射：已映射 ${state.optLong("mappedBlocks")} · 跳过 ${state.optLong("skippedBlocks")} · 待映射 ${state.optLong("unsupportedBlocks")}\n" +
            "状态：$proj"
    }

    private fun validateBuildingExtension(formats: JSONObject, extension: String) {
        val supported = formats.getJSONArray("formats")
        if ((0 until supported.length()).none { supported.getString(it) == extension }) {
            throw IOException("当前不支持建筑格式 .$extension")
        }
    }

    private fun scrollPane(context: Context, child: View): ScrollView = KraftKit.scrollView(context).apply {
        isFillViewport = true
        isVerticalScrollBarEnabled = true
        isScrollbarFadingEnabled = true
        overScrollMode = View.OVER_SCROLL_NEVER
        addView(child, FrameLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
    }
}
