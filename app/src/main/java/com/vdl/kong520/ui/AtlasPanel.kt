package com.vdl.kong520.ui

import android.app.Activity
import android.app.Dialog
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.text.InputType
import android.text.TextUtils
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.Window
import android.view.WindowManager
import android.widget.CheckBox
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.HorizontalScrollView
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import org.json.JSONObject
import java.util.Locale
import java.util.UUID
import kotlin.math.floor

/** Full-screen immersive Memory Atlas matching legacy MemoryAtlasUi floating kraft HUD layout. */
internal class AtlasPanel(
    private val activity: Activity,
    private val icons: AtlasIcons,
    private val saveIcon: (IntArray, (String) -> Unit) -> Unit,
    private val write: (String, JSONObject) -> Unit,
    private val onViewChanged: () -> Unit,
    private val onPick: (JSONObject, (Int, Int, Int) -> Unit) -> Unit
) : Dialog(KraftScale.context(activity)) {
    private fun dp(value: Int) = KraftKit.dp(context, value)
    private var popup: Dialog? = null
    private val canvas = AtlasCanvas(context, icons) { popup?.isShowing == true }
    private val zoomLevels = intArrayOf(8, 12, 18, 24, 32, 48, 64)
    private var zoom = 2

    private val dimBadge = TextView(context).apply {
        text = "地表"
        textSize = 10f
        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        setTextColor(KraftKit.vermilion(context))
        background = KraftKit.badgeStamp(context)
        setPadding(dp(7), dp(2), dp(7), dp(2))
        setSingleLine(true)
    }
    private val coordsLine = TextView(context).apply {
        text = "等待进入存档"
        textSize = 11.5f
        typeface = Typeface.MONOSPACE
        setTextColor(KraftKit.ink(context))
        setSingleLine(true)
    }
    private val statsLine = TextView(context).apply {
        text = "拖动翻看已探索地形"
        textSize = 10f
        setTextColor(KraftKit.inkSecondary(context))
        setSingleLine(true)
    }
    private val layerChip = hudChip("图层", ::chooseLayer)
    private val cluesChip = hudChip("线索", ::showClues).apply { visibility = View.GONE }
    private val centerChip = hudChip("返回玩家") {
        canvas.focus = null
        syncCenterChip()
    }
    private val noticePill = TextView(context).apply {
        text = "拖动翻看 · 双指缩放 · 长按地形标点"
        textSize = 10.5f
        setTextColor(KraftKit.inkSecondary(context))
        background = KraftKit.hudSurface(context, seed = 239L)
        setPadding(dp(10), dp(4), dp(10), dp(4))
        setSingleLine(true)
    }
    private val statusPlaque = TextView(context).apply {
        text = "正在等待存档地形数据…"
        textSize = 13f
        typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
        gravity = Gravity.CENTER
        setTextColor(KraftKit.ink(context))
        background = KraftKit.modalSurface(context, seed = 251L)
        setPadding(dp(20), dp(14), dp(20), dp(14))
    }
    private val modeButtons = LinkedHashMap<AtlasMode, TextView>()
    private val titleCard: LinearLayout by lazy { buildTitleCartouche() }

    init {
        requestWindowFeature(Window.FEATURE_NO_TITLE)
        setOwnerActivity(activity)
        canvas.zoom = { delta ->
            val next = zoom + delta
            if (next in zoomLevels.indices) {
                zoom = next
                refreshZoomLabel()
                onViewChanged()
            }
        }
        canvas.mark = ::edit
        canvas.onViewChanged = onViewChanged
        canvas.pick = { req -> onPick(req) { x, y, z -> edit(x, y, z, null) } }

        val stage = FrameLayout(context)
        stage.addView(canvas, FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
        stage.addView(AntiqueBorderOverlay(context), FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))

        stage.addView(titleCard, FrameLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT, Gravity.TOP or Gravity.START).apply {
            setMargins(dp(12), dp(12), dp(12), 0)
        })

        val topRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            listOf(
                layerChip,
                cluesChip,
                hudChip("标记此处", ::markHere),
                hudChip("标记簿", ::notes),
                centerChip,
                hudChip("设置", ::settings)
            ).forEachIndexed { idx, chip ->
                addView(chip, LinearLayout.LayoutParams(WRAP_CONTENT, dp(32)).apply {
                    if (idx > 0) marginStart = dp(6)
                })
            }
        }
        val topScroll = HorizontalScrollView(context).apply {
            isHorizontalScrollBarEnabled = false
            overScrollMode = View.OVER_SCROLL_NEVER
            addView(topRow)
        }
        stage.addView(topScroll, FrameLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT, Gravity.TOP or Gravity.END).apply {
            topMargin = dp(12)
            marginEnd = dp(92)
            marginStart = dp(264)
        })

        val closeChip = TextView(context).apply {
            text = "✕ 关闭"
            textSize = 11.5f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            gravity = Gravity.CENTER
            setSingleLine(true)
            setTextColor(KraftKit.onVermilion(context))
            background = KraftKit.primaryButton(context, radiusDp = 3f)
            setPadding(dp(11), 0, dp(11), 0)
            KraftKit.bindPressFeedback(this)
            setOnClickListener { dismiss() }
        }
        stage.addView(closeChip, FrameLayout.LayoutParams(WRAP_CONTENT, dp(32), Gravity.TOP or Gravity.END).apply {
            topMargin = dp(12)
            marginEnd = dp(12)
        })

        val zoomDock = buildZoomRocker()
        stage.addView(zoomDock, FrameLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT, Gravity.END or Gravity.CENTER_VERTICAL).apply {
            marginEnd = dp(12)
        })

        val bottomDock = buildBottomDock()
        stage.addView(bottomDock, FrameLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT, Gravity.BOTTOM or Gravity.CENTER_HORIZONTAL).apply {
            bottomMargin = dp(12)
        })

        stage.addView(statusPlaque, FrameLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT, Gravity.CENTER))
        syncModeBar()
        syncCenterChip()
        setContentView(stage)
    }

    override fun onStart() {
        super.onStart()
        window?.apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            setDimAmount(0f)
            clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND)
            setLayout(MATCH_PARENT, MATCH_PARENT)
            KraftKit.applyFullscreenWindow(this)
        }
    }

    override fun onStop() {
        icons.close()
        popup?.dismiss()
        super.onStop()
    }

    fun request(survey: Boolean = true): JSONObject {
        val (rw, rh) = canvas.rasterSize()
        val ppc = minOf(rw, rh).toDouble() / (2 * zoomLevels[zoom] + 1)
        val input = JSONObject()
            .put("width", rw)
            .put("height", rh)
            .put("pixelsPerCell", ppc)
            .put("mode", canvas.mode.name)
            .put("fadeMinutes", canvas.fadeMinutes())
            .put("dark", ModuleAppearance.isDark(context))
            .put("details", true)
            .put("contours", canvas.mode == AtlasMode.PLAN)
            .put("survey", survey)
            .put("viewing", true)
        canvas.focus?.let {
            input.put("worldSession", it.world).put("layer", it.layer)
                .put("centerX", it.x).put("centerZ", it.z)
        }
        return input
    }

    fun render(frame: AtlasFrame) {
        val previous = canvas.frame
        if (previous?.session != frame.session || previous.active != frame.active || previous.layer != frame.layer) {
            icons.close()
            popup?.dismiss()
        }
        canvas.frame = frame
        statusPlaque.visibility = View.GONE
        val layerTitle = title(frame.layer)
        dimBadge.text = if (frame.editable) layerTitle else "只读 · $layerTitle"
        layerChip.text = "图层 · $layerTitle"
        refreshZoomLabel()
        val count = frame.data.getInt("explored")
        val steps = frame.data.getInt("walked")
        statsLine.text = "已探索 $count 格 · 足迹 $steps"
        cluesChip.visibility = if (frame.clues.isNotEmpty() || frame.data.has("cluesReason")) View.VISIBLE else View.GONE
        titleCard.requestLayout()
        syncCenterChip()
    }

    fun waiting(reason: String) {
        icons.close()
        popup?.dismiss()
        canvas.frame = null
        statusPlaque.visibility = View.VISIBLE
        statusPlaque.text = reason
        dimBadge.text = "等待"
        coordsLine.text = reason
        statsLine.text = "进入存档后自动开始记录"
        cluesChip.visibility = View.GONE
        syncCenterChip()
    }

    private fun buildTitleCartouche(): LinearLayout = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        minimumWidth = dp(244)
        background = KraftKit.hudSurface(context, seed = 223L)
        setPadding(dp(12), dp(8), dp(14), dp(8))
        addView(LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            addView(TextView(context).apply {
                text = "✦"
                textSize = 13f
                setTextColor(KraftKit.brass(context))
                setPadding(0, 0, dp(5), 0)
            })
            addView(TextView(context).apply {
                text = "探险图志"
                textSize = 14.5f
                typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
                setTextColor(KraftKit.ink(context))
                setSingleLine(true)
            })
            addView(dimBadge, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { marginStart = dp(8) })
        }, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
        addView(KraftKit.giltRule(context), LinearLayout.LayoutParams(MATCH_PARENT, dp(1).coerceAtLeast(1)).apply {
            topMargin = dp(5)
            bottomMargin = dp(5)
        })
        addView(coordsLine, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
        addView(statsLine, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { topMargin = dp(2) })
    }

    private fun buildZoomRocker(): LinearLayout = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        background = KraftKit.hudSurface(context, seed = 227L)
        setPadding(dp(3), dp(3), dp(3), dp(3))
        addView(zoomButton("+") { canvas.zoom(-1) }, LinearLayout.LayoutParams(dp(36), dp(36)))
        addView(KraftKit.giltRule(context), LinearLayout.LayoutParams(MATCH_PARENT, dp(1).coerceAtLeast(1)).apply {
            topMargin = dp(2)
            bottomMargin = dp(2)
        })
        addView(zoomButton("−") { canvas.zoom(1) }, LinearLayout.LayoutParams(dp(36), dp(36)))
    }

    private fun zoomButton(symbol: String, onClick: () -> Unit): TextView = TextView(context).apply {
        text = symbol
        textSize = 18f
        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        gravity = Gravity.CENTER
        setTextColor(KraftKit.ink(context))
        KraftKit.bindPressFeedback(this)
        setOnClickListener { onClick() }
    }

    private fun buildBottomDock(): LinearLayout {
        val modeBar = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            background = KraftKit.hudSurface(context, seed = 229L)
            setPadding(dp(4), dp(4), dp(4), dp(4))
        }
        val labels = mapOf(
            AtlasMode.RELIEF to "2.5D 立体",
            AtlasMode.FLAT to "平面斜视",
            AtlasMode.PLAN to "正俯视"
        )
        AtlasMode.entries.forEachIndexed { idx, mode ->
            val btn = TextView(context).apply {
                text = labels.getValue(mode)
                textSize = 11.5f
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                gravity = Gravity.CENTER
                setSingleLine(true)
                setPadding(dp(11), dp(5), dp(11), dp(5))
                KraftKit.bindPressFeedback(this)
                setOnClickListener {
                    canvas.configure(mode, canvas.markers, canvas.avatar, canvas.fadeMinutes())
                    syncModeBar()
                }
            }
            modeButtons[mode] = btn
            modeBar.addView(btn, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply {
                if (idx > 0) marginStart = dp(4)
            })
        }
        return LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            addView(noticePill, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { bottomMargin = dp(6) })
            addView(modeBar, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
        }
    }

    private fun hudChip(label: String, action: () -> Unit): TextView = TextView(context).apply {
        text = label
        textSize = 11.5f
        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        gravity = Gravity.CENTER
        setSingleLine(true)
        ellipsize = TextUtils.TruncateAt.END
        setTextColor(KraftKit.ink(context))
        background = KraftKit.hudSurface(context, seed = 233L + label.hashCode())
        setPadding(dp(10), 0, dp(10), 0)
        KraftKit.bindPressFeedback(this)
        setOnClickListener { action() }
    }

    private fun syncModeBar() {
        for ((mode, btn) in modeButtons) {
            val selected = mode == canvas.mode
            btn.background = if (selected) KraftKit.primaryButton(context, radiusDp = 2f) else null
            btn.setTextColor(if (selected) KraftKit.onVermilion(context) else KraftKit.ink(context))
        }
    }

    private fun syncCenterChip() {
        val detached = canvas.focus != null
        centerChip.background = if (detached) KraftKit.primaryButton(context, radiusDp = 3f)
        else KraftKit.hudSurface(context, seed = 241L)
        centerChip.setTextColor(if (detached) KraftKit.onVermilion(context) else KraftKit.ink(context))
    }

    private fun refreshZoomLabel() {
        val frame = canvas.frame ?: return
        val x = floor(frame.playerX).toInt()
        val y = floor(frame.data.getDouble("y")).toInt()
        val z = floor(frame.playerZ).toInt()
        val scale = 18.0 / zoomLevels[zoom]
        coordsLine.text = String.format(Locale.ROOT, "X %d  Y %d  Z %d  ·  %.1f×", x, y, z, scale)
    }

    private fun title(id: Int) = when (id) {
        10000 -> "地表"
        10002 -> "末地"
        10003 -> "下界顶层"
        else -> "高度 ${id * 16}–${id * 16 + 15}"
    }

    private fun chooseLayer() {
        val frame = canvas.frame ?: return
        val labels = frame.layers.map(::title).toTypedArray()
        popup = KraftDialog.items(context, "已探索层级", labels, onSelected = { index ->
            val x = canvas.focus?.x ?: frame.centerX
            val z = canvas.focus?.z ?: frame.centerZ
            canvas.focus = AtlasFocus(frame.session, frame.layers[index], x, z)
            syncCenterChip()
        }).also { it.show() }
    }

    private fun settings() {
        val markers = CheckBox(context).apply {
            text = "显示地图与世界标点"
            isChecked = canvas.markers
            setTextColor(KraftKit.ink(context))
            KraftKit.styleCheckBox(this)
        }
        val avatar = CheckBox(context).apply {
            text = "显示自身箭头与风景气泡"
            isChecked = canvas.avatar
            setTextColor(KraftKit.ink(context))
            KraftKit.styleCheckBox(this)
        }
        val minimap = CheckBox(context).apply {
            text = "游戏内显示悬浮小地图"
            isChecked = canvas.minimap
            setTextColor(KraftKit.ink(context))
            KraftKit.styleCheckBox(this)
        }
        val minutes = EditText(context).apply {
            inputType = InputType.TYPE_CLASS_NUMBER
            setText(canvas.fadeMinutes().toString())
            setTextColor(KraftKit.ink(context))
            KraftKit.styleInput(this)
            setPadding(dp(10), dp(7), dp(10), dp(7))
        }
        val form = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            addView(markers)
            addView(avatar)
            addView(minimap)
            addView(TextView(context).apply {
                text = "旧足迹区域淡化时间（20–10080 分钟）"
                textSize = 12f
                setTextColor(KraftKit.inkSecondary(context))
                setPadding(0, dp(8), 0, dp(4))
            })
            addView(minutes)
        }
        popup = KraftDialog.build(
            context = context,
            title = "图志显示设置",
            body = KraftKit.scrollView(context).apply { addView(form) },
            actions = listOf(
                KraftDialog.Action("取消", primary = false),
                KraftDialog.Action("应用", primary = true, autoDismiss = false) { dialog, _ ->
                    val fade = minutes.text.toString().toIntOrNull()
                    if (fade == null || fade !in 20..10080) {
                        KraftToast.rejectInput(activity, minutes, "请输入 20 至 10080 分钟")
                        return@Action
                    }
                    canvas.configure(canvas.mode, markers.isChecked, avatar.isChecked, fade, minimap.isChecked)
                    dialog.dismiss()
                }
            )
        ).also { it.show() }
    }

    private fun showClues() {
        val frame = checkNotNull(canvas.frame)
        val entries = frame.clues.map { clue ->
            val span = clue.radius * 2
            "${clue.name}  ·  $span × $span 格\n范围中心 X ${clue.x}  Z ${clue.z}"
        }
        popup = KraftDialog.items(context, "地图线索", entries.toTypedArray(), onSelected = { index ->
            val clue = frame.clues[index]
            zoom = zoomLevels.lastIndex
            canvas.selectedClue = clue
            canvas.focus = AtlasFocus(frame.session, frame.layer, clue.x.toDouble(), clue.z.toDouble())
            refreshZoomLabel()
            syncCenterChip()
        }, negative = "关闭").also { it.show() }
        if (frame.data.has("cluesReason"))
            KraftToast.show(activity, frame.data.getString("cluesReason"), KraftToast.LONG_MS)
    }

    private fun notes() {
        val frame = canvas.frame ?: return
        if (frame.notes.isEmpty()) {
            KraftToast.show(activity, "还没有标记")
            return
        }
        val rows = frame.notes.map { note ->
            "${note.getString("name")}    ${note.getInt("x")}, ${note.getInt("y")}, ${note.getInt("z")}"
        }.toTypedArray()
        popup = KraftDialog.items(context, "标记簿", rows, onSelected = { index ->
            val note = frame.notes[index]
            val x = note.getInt("x")
            val z = note.getInt("z")
            val target = note.getInt("layer")
            if (target !in frame.layers) {
                KraftToast.show(activity, "这一层还没有留下记忆")
                return@items
            }
            canvas.focus = AtlasFocus(frame.session, target, x.toDouble(), z.toDouble())
            syncCenterChip()
            if (target == frame.layer) edit(x, note.getInt("y"), z, note)
        }).also { it.show() }
    }

    private fun markHere() {
        val frame = canvas.frame ?: return
        edit(floor(frame.playerX).toInt(), floor(frame.data.getDouble("y")).toInt(),
            floor(frame.playerZ).toInt(), null)
    }

    private fun edit(x: Int, y: Int, z: Int, note: JSONObject?) {
        val frame = checkNotNull(canvas.frame)
        if (!frame.editable || (canvas.focus?.layer ?: frame.layer) != frame.layer) {
            KraftToast.show(activity, "当前图层仅可查看坐标  $x  $y  $z")
            return
        }
        val field = EditText(context).apply {
            hint = "标记名称，最多 40 个字符"
            setSingleLine()
            setTextColor(KraftKit.ink(context))
            setHintTextColor(KraftKit.inkMuted(context))
            KraftKit.styleInput(this)
            setPadding(dp(10), dp(7), dp(10), dp(7))
            if (note != null) setText(note.getString("name"))
        }
        val input = JSONObject().put("worldSession", frame.session)
        if (note == null) {
            input.put("id", UUID.randomUUID().toString()).put("version", 0)
                .put("x", x).put("y", y).put("z", z).put("layer", frame.layer).put("icon", "flag")
        } else {
            for (key in note.keys()) input.put(key, note.get(key))
        }
        val icon = ImageView(context).apply {
            contentDescription = "选择图徽"
            setImageBitmap(icons.image(input.getString("icon")))
        }
        val choose = KraftDialog.button(context, "选择或绘制图徽", primary = false) {
            icons.choose(saveIcon) { key ->
                input.put("icon", key)
                icon.setImageBitmap(icons.image(key))
            }
        }
        val content = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            addView(field)
            addView(LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                addView(icon, LinearLayout.LayoutParams(dp(42), dp(42)).apply { marginEnd = dp(10) })
                addView(choose, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
            }, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = dp(10) })
        }
        val actions = mutableListOf<KraftDialog.Action>()
        if (note != null) actions += KraftDialog.Action("删除", primary = false) { _, _ -> write("delete", input) }
        actions += KraftDialog.Action("取消", primary = false)
        actions += KraftDialog.Action("保存", primary = true, autoDismiss = false) { window, _ ->
            val name = field.text.toString()
            if (name.isBlank() || name.codePointCount(0, name.length) > 40) {
                KraftToast.rejectInput(activity, field, "请输入 1 至 40 个字符")
                return@Action
            }
            write(if (note == null) "add" else "update", input.put("name", name))
            window.dismiss()
        }
        val window = KraftDialog.build(context, "标记  $x  $y  $z", content, actions)
        popup = window
        window.setOnDismissListener { icons.close() }
        window.show()
    }

    private class AntiqueBorderOverlay(context: android.content.Context) : View(context) {
        private val density = context.resources.displayMetrics.density
        private val outer = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 2f * density
            color = 0xbb7a5a3a.toInt()
        }
        private val inner = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 1f * density
            color = 0x88a87d38.toInt()
        }

        init {
            isClickable = false
            isFocusable = false
        }

        override fun onDraw(canvas: Canvas) {
            val w = width.toFloat()
            val h = height.toFloat()
            val o = 3f * density
            val i = 7f * density
            canvas.drawRect(o, o, w - o, h - o, outer)
            canvas.drawRect(i, i, w - i, h - i, inner)
        }
    }
}
