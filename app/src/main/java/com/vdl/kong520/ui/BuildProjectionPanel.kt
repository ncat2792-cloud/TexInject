package com.vdl.kong520.ui

import android.app.Activity
import android.content.Context
import android.app.Dialog
import android.net.Uri
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.CheckBox
import android.widget.LinearLayout
import android.widget.SeekBar
import android.widget.TextView
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.feature.FeatureRegistry
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.util.Locale
import java.util.concurrent.Executor
import kotlin.math.roundToInt

/** Legacy-aligned two-pane Build Projection panel reading from `files/netease/` with live ProjectionSettings controls. */
internal class BuildProjectionPanel(
    private val activity: Activity,
    private val worker: Executor,
    private val openPixelArt: () -> Unit,
    private val message: (String) -> Unit
) {
    private val ui: Context = KraftScale.context(activity)
    fun open(): Dialog {
        val d = KraftKit.dp(ui, 1)
        val layerModes = listOf("all", "atOrAbove", "atOrBelow", "single", "range")
        val layerLabels = listOf("全部", "以上", "以下", "单层", "范围")
        val rotateAngles = listOf(0, 90, 180, 270)
        val rotateLabels = listOf("0°", "90°", "180°", "270°")
        var revision: String? = null
        var loadedReady = false
        var usePlayerAnchor = true
        var layerModeIndex = 0
        var rotateXIndex = 0
        var rotateYIndex = 0
        var busy = false
        var syncingUi = false
        var picker: Dialog? = null
        val actionViews = mutableListOf<TextView>()

        val docSummary = TextView(ui).apply {
            text = "正在读取投影状态…"
            textSize = 12f
            setTextColor(KraftKit.ink(ui))
            setLineSpacing(d * 3f, 1f)
        }
        val outlineCheck = CheckBox(ui).apply {
            text = "显示方块轮廓线"
            textSize = 12f
            setTextColor(KraftKit.ink(ui))
            KraftKit.styleCheckBox(this)
        }
        val opacityValue = TextView(ui).apply { textSize = 11.5f; setTextColor(KraftKit.vermilion(ui)) }
        val opacitySeek = seekBar(95) // 5..100%
        val rangeValue = TextView(ui).apply { textSize = 11.5f; setTextColor(KraftKit.vermilion(ui)) }
        val rangeSeek = seekBar(63) // 1..64 chunks
        val printerEnableCheck = CheckBox(ui).apply {
            text = "开启投影打印机（自动放置范围内合法方块）"
            textSize = 11.5f
            setTextColor(KraftKit.ink(ui))
            KraftKit.styleCheckBox(this)
        }
        val printerBackpackCheck = CheckBox(ui).apply {
            text = "打印机自动从背包提取材料"
            textSize = 11.5f
            setTextColor(KraftKit.ink(ui))
            KraftKit.styleCheckBox(this)
            isChecked = true
        }
        val printerRateValue = TextView(ui).apply { textSize = 11.5f; setTextColor(KraftKit.vermilion(ui)) }
        val printerRateSeek = seekBar(19) // 1..20 blocks/sec
        val printerOverlayCheck = CheckBox(ui).apply {
            text = "显示投影打印机悬浮控台"
            textSize = 11.5f
            setTextColor(KraftKit.ink(ui))
            KraftKit.styleCheckBox(this)
            isChecked = BuildProjectionPrinterOverlay.isEnabled(activity)
        }
        val materialOverlayCheck = CheckBox(ui).apply {
            text = "显示材料对比悬浮清单"
            textSize = 11.5f
            setTextColor(KraftKit.ink(ui))
            KraftKit.styleCheckBox(this)
            isChecked = BuildProjectionMaterialOverlay.isEnabled(activity)
        }
        val speedInput = BuildPanelKit.inputField(ui, "1..200000", "20", numeric = true, signed = false)
        val worldSpaceCheck = CheckBox(ui).apply {
            text = "使用世界 Y 坐标（取消则使用建筑相对层高）"
            textSize = 11.5f
            setTextColor(KraftKit.ink(ui))
            KraftKit.styleCheckBox(this)
        }
        val minYInput = BuildPanelKit.inputField(ui, "起始 / 单层 Y", "0", numeric = true, signed = true)
        val maxYInput = BuildPanelKit.inputField(ui, "结束层 Y", "0", numeric = true, signed = true)

        lateinit var workspace: BuildPanelKit.Workspace
        lateinit var xyz: BuildPanelKit.XyzFields
        lateinit var setLayerModeUi: (Int) -> Unit
        lateinit var setRotateXUi: (Int) -> Unit
        lateinit var setRotateYUi: (Int) -> Unit

        fun updateLayerFieldVisibility() {
            val mode = layerModes[layerModeIndex]
            minYInput.isEnabled = mode in setOf("atOrAbove", "single", "range")
            maxYInput.isEnabled = mode in setOf("atOrBelow", "range")
            minYInput.alpha = if (minYInput.isEnabled) 1f else 0.45f
            maxYInput.alpha = if (maxYInput.isEnabled) 1f else 0.45f
        }

        fun setControlsEnabled(enabled: Boolean) {
            actionViews.forEach { it.isEnabled = enabled; it.alpha = if (enabled) 1f else 0.5f }
        }

        fun renderStatus(state: JSONObject) {
            syncingUi = true
            try {
                revision = state.getString("revision")
                loadedReady = state.optBoolean("ready", false)
                val wrong = state.optLong("wrongBlocks", 0L)
                workspace.badge.text = when {
                    state.optBoolean("projecting", false) && wrong > 0L -> "放错 $wrong"
                    state.optBoolean("projecting", false) -> "投影中"
                    loadedReady -> "已载入"
                    else -> "未载入"
                }
                docSummary.text = BuildPanelKit.describeDocument(state)
                outlineCheck.isChecked = state.optBoolean("outline", true)
                val pct = (state.optDouble("opacity", 0.65) * 100.0).roundToInt().coerceIn(5, 100)
                opacitySeek.progress = pct - 5
                opacityValue.text = "$pct%"
                val chunks = state.optInt("rangeChunks", 12).coerceIn(1, 64)
                rangeSeek.progress = chunks - 1
                rangeValue.text = "$chunks 区块"
                printerEnableCheck.isChecked = state.optBoolean("printerEnabled", false)
                printerBackpackCheck.isChecked = state.optBoolean("printerPullFromBackpack", true)
                val pRate = state.optInt("printerRate", 4).coerceIn(1, 20)
                printerRateSeek.progress = pRate - 1
                printerRateValue.text = "$pRate 方块/秒"
                printerOverlayCheck.isChecked = BuildProjectionPrinterOverlay.isEnabled(activity)
                materialOverlayCheck.isChecked = BuildProjectionMaterialOverlay.isEnabled(activity)
                speedInput.setText(state.optInt("blocksPerSecond", 20).toString())
                val mode = state.optString("layerMode", "all")
                layerModeIndex = layerModes.indexOf(mode).coerceAtLeast(0)
                setLayerModeUi(layerModeIndex)
                rotateXIndex = rotateAngles.indexOf(state.optInt("rotateX", 0)).coerceAtLeast(0)
                rotateYIndex = rotateAngles.indexOf(state.optInt("rotateY", 0)).coerceAtLeast(0)
                setRotateXUi(rotateXIndex)
                setRotateYUi(rotateYIndex)
                worldSpaceCheck.isChecked = state.optString("layerSpace", "relative") == "world"
                minYInput.setText(state.optInt("minY", 0).toString())
                maxYInput.setText(state.optInt("maxY", 0).toString())
                updateLayerFieldVisibility()
                val origin = state.optJSONArray("origin")
                if (origin != null && origin.length() == 3 && state.optBoolean("projecting", false)) {
                    xyz.set(PlayerBlockPos(origin.getInt(0), origin.getInt(1), origin.getInt(2)))
                }
            } finally {
                syncingUi = false
            }
        }

        fun attempt(work: () -> JSONObject): Result<JSONObject> = try {
            Result.success(work())
        } catch (error: NativeFailure) {
            Result.failure(error)
        } catch (error: IOException) {
            Result.failure(error)
        } catch (error: SecurityException) {
            Result.failure(error)
        }

        fun run(work: () -> JSONObject, toastText: String? = null) {
            if (busy) return
            busy = true
            setControlsEnabled(false)
            worker.execute {
                val res = attempt(work)
                activity.runOnUiThread {
                    busy = false
                    if (!workspace.dialog.isShowing) return@runOnUiThread
                    setControlsEnabled(true)
                    res.onSuccess { state ->
                        renderStatus(state)
                        if (toastText != null) message(toastText)
                    }.onFailure {
                        message(it.message ?: "操作失败")
                    }
                }
            }
        }

        fun loadFile(file: File) {
            val ext = file.extension.lowercase(Locale.ROOT)
            if (ext in IMAGE_EXTENSIONS) {
                workspace.dialog.dismiss()
                openPixelArt()
                return
            }
            run({ BuildPanelKit.loadBuildingFile(activity, file, syncTextures = true) }, "已载入投影文件 ${file.name}")
        }

        fun loadUri(uri: Uri) {
            run({ BuildPanelKit.loadBuildingUri(activity, uri, syncTextures = true) }, "已载入投影文件")
        }

        fun pushQuickSetting(patch: JSONObject) {
            if (syncingUi) return
            worker.execute {
                val res = attempt { FeatureRegistry.action("building", "configure", patch) }
                activity.runOnUiThread {
                    if (!workspace.dialog.isShowing) return@runOnUiThread
                    res.onSuccess { state ->
                        revision = state.getString("revision")
                        docSummary.text = BuildPanelKit.describeDocument(state)
                    }.onFailure { message(it.message ?: "更新设置失败") }
                }
            }
        }

        workspace = BuildPanelKit.createWorkspace(
            activity = activity,
            eyebrow = "建筑工具 · 固定目录 files/netease/",
            title = "建筑投影",
            subtitle = "真实方块样式投影 · 支持透明度实时调节与放错标红提示",
            seed = 457L,
            onShow = {
                worker.execute {
                    val res = attempt {
                        var status = FeatureRegistry.query("building")
                        if (status.optBoolean("ready", false) && !status.optBoolean("texturesReady", false)) {
                            ProjectionTextures.sync(activity)
                            status = FeatureRegistry.query("building")
                        }
                        status
                    }
                    activity.runOnUiThread {
                        if (!workspace.dialog.isShowing) return@runOnUiThread
                        res.onSuccess(::renderStatus).onFailure { docSummary.text = it.message ?: "无法读取状态" }
                    }
                }
            },
            onDismiss = { picker?.dismiss() }
        )

        val fileCard = BuildPanelKit.sectionCard(ui, "01", "投影文件").apply {
            addView(docSummary)
            val row = LinearLayout(ui).apply { orientation = LinearLayout.HORIZONTAL }
            val pickBtn = BuildPanelKit.compactButton(ui, "选择投影文件", primary = false) {
                picker?.dismiss()
                picker = NeteaseFileDirectory.showPicker(
                    activity = activity,
                    title = "选择投影文件",
                    subtitle = "来自 files/netease/ · 建筑文件或图片（PNG/JPG 转像素画）",
                    extensions = PROJECTION_EXTENSIONS,
                    fallbackMime = "*/*",
                    onFile = ::loadFile,
                    onUri = ::loadUri
                )
            }
            val matBtn = BuildPanelKit.compactButton(ui, "材料映射") {
                BuildPanelKit.showMaterialsDialog(activity, worker, message)
            }
            actionViews += listOf(pickBtn, matBtn)
            row.addView(pickBtn, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
            row.addView(matBtn, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { marginStart = d * 6 })
            BuildPanelKit.addSpacer(this, row, 8)
        }
        workspace.leftColumn.addView(fileCard)

        val anchorCard = BuildPanelKit.sectionCard(ui, "02", "投影锚点")
        val (anchorChoice, _) = BuildPanelKit.choiceBar(ui, listOf("玩家脚下", "指定坐标"), 0) { idx ->
            usePlayerAnchor = idx == 0
            xyz.container.visibility = if (usePlayerAnchor) View.GONE else View.VISIBLE
        }
        anchorCard.addView(anchorChoice)
        xyz = BuildPanelKit.xyzFields(ui, 0, 64, 0, "获取自身坐标") {
            NeteaseFileDirectory.queryPlayerPosition(worker, { pos ->
                if (!workspace.dialog.isShowing) return@queryPlayerPosition
                xyz.set(pos)
            }, message)
        }
        xyz.container.visibility = View.GONE
        BuildPanelKit.addSpacer(anchorCard, xyz.container, 6)
        anchorCard.addView(TextView(ui).apply {
            text = "X 轴旋转（即时生效）"
            textSize = 11f
            setTextColor(KraftKit.inkMuted(ui))
            setPadding(0, d * 8, 0, d * 4)
        })
        val (rotXBar, rotXUpdater) = BuildPanelKit.choiceBar(ui, rotateLabels, 0) { idx ->
            rotateXIndex = idx
            pushQuickSetting(JSONObject().put("rotateX", rotateAngles[idx]))
        }
        setRotateXUi = rotXUpdater
        anchorCard.addView(rotXBar)
        anchorCard.addView(TextView(ui).apply {
            text = "Y 轴旋转（即时生效）"
            textSize = 11f
            setTextColor(KraftKit.inkMuted(ui))
            setPadding(0, d * 6, 0, d * 4)
        })
        val (rotYBar, rotYUpdater) = BuildPanelKit.choiceBar(ui, rotateLabels, 0) { idx ->
            rotateYIndex = idx
            pushQuickSetting(JSONObject().put("rotateY", rotateAngles[idx]))
        }
        setRotateYUi = rotYUpdater
        anchorCard.addView(rotYBar)
        BuildPanelKit.addSpacer(workspace.leftColumn, anchorCard, 8)

        fun pushPrinterSetting(patch: JSONObject) {
            if (syncingUi) return
            worker.execute {
                val res = attempt { FeatureRegistry.action("building", "configurePrinter", patch) }
                activity.runOnUiThread {
                    res.onFailure { message(it.message ?: "更新投影打印机设置失败") }
                }
            }
        }
        printerEnableCheck.setOnCheckedChangeListener { _, checked ->
            pushPrinterSetting(JSONObject().put("enabled", checked))
            if (checked && !syncingUi) {
                BuildProjectionPrinterOverlay.setVisible(activity, worker, true)
                printerOverlayCheck.isChecked = true
            }
        }
        printerBackpackCheck.setOnCheckedChangeListener { _, checked ->
            pushPrinterSetting(JSONObject().put("pullFromBackpack", checked))
        }
        printerOverlayCheck.setOnCheckedChangeListener { _, checked ->
            if (!syncingUi) BuildProjectionPrinterOverlay.setVisible(activity, worker, checked)
        }
        materialOverlayCheck.setOnCheckedChangeListener { _, checked ->
            if (!syncingUi) BuildProjectionMaterialOverlay.setEnabled(activity, worker, checked)
        }
        val printerCard = BuildPanelKit.sectionCard(ui, "03", "投影打印机与悬浮清单").apply {
            addView(printerEnableCheck)
            addView(printerBackpackCheck)
            addView(sliderRow(
                "投影打印速度（生存模式合法放置）", printerRateValue, printerRateSeek,
                onChanged = { progress -> printerRateValue.text = "${progress + 1} 方块/秒" },
                onReleased = { progress -> pushPrinterSetting(JSONObject().put("rate", progress + 1)) }
            ))
            addView(printerOverlayCheck)
            addView(materialOverlayCheck)
        }
        BuildPanelKit.addSpacer(workspace.leftColumn, printerCard, 8)

        outlineCheck.setOnCheckedChangeListener { _, checked ->
            pushQuickSetting(JSONObject().put("outline", checked))
        }
        val displayCard = BuildPanelKit.sectionCard(ui, "04", "投影显示设置", recessed = true).apply {
            addView(outlineCheck)
            addView(sliderRow(
                "投影透明度（松手即时生效）", opacityValue, opacitySeek,
                onChanged = { progress -> opacityValue.text = "${progress + 5}%" },
                onReleased = { progress -> pushQuickSetting(JSONObject().put("opacity", (progress + 5) / 100.0)) }
            ))
            addView(sliderRow(
                "可视范围（松手即时生效）", rangeValue, rangeSeek,
                onChanged = { progress -> rangeValue.text = "${progress + 1} 区块" },
                onReleased = { progress -> pushQuickSetting(JSONObject().put("rangeChunks", progress + 1)) }
            ))
            addView(TextView(ui).apply {
                text = "施工打印速度（方块/秒）"
                textSize = 11f
                setTextColor(KraftKit.inkMuted(ui))
                setPadding(0, d * 6, 0, d * 3)
            })
            addView(speedInput)
            addView(TextView(ui).apply {
                text = "分层显示模式"
                textSize = 11f
                setTextColor(KraftKit.inkMuted(ui))
                setPadding(0, d * 8, 0, d * 4)
            })
            val (modeBar, modeUpdater) = BuildPanelKit.choiceBar(ui, layerLabels, layerModeIndex) { idx ->
                layerModeIndex = idx
                updateLayerFieldVisibility()
            }
            setLayerModeUi = modeUpdater
            addView(modeBar)
            BuildPanelKit.addSpacer(this, worldSpaceCheck, 6)
            val yRow = LinearLayout(ui).apply {
                orientation = LinearLayout.HORIZONTAL
                addView(minYInput, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
                addView(maxYInput, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginStart = d * 6 })
            }
            BuildPanelKit.addSpacer(this, yRow, 4)
            val applySettingsBtn = BuildPanelKit.compactButton(ui, "应用显示设置", primary = false) {
                val bps = speedInput.text.toString().trim().toIntOrNull()
                if (bps == null || bps !in 1..200000) {
                    KraftToast.rejectInput(activity, speedInput, "请输入 1..200000")
                    return@compactButton
                }
                val minY = minYInput.text.toString().trim().toIntOrNull()
                val maxY = maxYInput.text.toString().trim().toIntOrNull()
                if (minY == null || maxY == null) {
                    message("请输入整数层高")
                    return@compactButton
                }
                val mode = layerModes[layerModeIndex]
                if (mode == "range" && minY > maxY) {
                    message("起始层不能大于结束层")
                    return@compactButton
                }
                val args = JSONObject()
                    .put("outline", outlineCheck.isChecked)
                    .put("opacity", (opacitySeek.progress + 5) / 100.0)
                    .put("rangeChunks", rangeSeek.progress + 1)
                    .put("blocksPerSecond", bps)
                    .put("layerMode", mode)
                    .put("layerSpace", if (worldSpaceCheck.isChecked) "world" else "relative")
                    .put("minY", minY)
                    .put("maxY", maxY)
                    .put("rotateX", rotateAngles[rotateXIndex])
                    .put("rotateY", rotateAngles[rotateYIndex])
                run({ FeatureRegistry.action("building", "configure", args) })
            }
            actionViews += applySettingsBtn
            BuildPanelKit.addSpacer(this, applySettingsBtn, 8)
        }
        workspace.rightColumn.addView(displayCard)

        val clearBtn = BuildPanelKit.footerButton(ui, "清除投影", primary = false) {
            BuildProjectionPrinterOverlay.hide()
            BuildProjectionMaterialOverlay.hide()
            run({ FeatureRegistry.action("building", "clear") })
        }
        val placeBtn = BuildPanelKit.footerButton(ui, "开启投影", primary = true) {
            val expected = revision
            if (expected == null || !loadedReady) {
                message("请先选择投影文件")
                return@footerButton
            }
            val args = JSONObject().put("revision", expected)
            if (usePlayerAnchor) {
                args.put("anchor", "player")
            } else {
                val pos = xyz.readOrNull()
                if (pos == null) {
                    message("请输入完整的整数 X/Y/Z 坐标")
                    return@footerButton
                }
                args.put("anchor", "coordinates").put("x", pos.x).put("y", pos.y).put("z", pos.z)
            }
            run({
                ProjectionTextures.sync(activity)
                val placed = FeatureRegistry.action("building", "placeProjection", args)
                activity.runOnUiThread {
                    BuildProjectionPrinterOverlay.showIfEnabled(activity, worker)
                    BuildProjectionMaterialOverlay.showIfEnabled(activity, worker)
                }
                placed
            })
        }
        actionViews += listOf(clearBtn, placeBtn)
        workspace.footer.addView(clearBtn)
        workspace.footer.addView(placeBtn, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { marginStart = d * 6 })
        return workspace.dialog
    }

    private fun seekBar(maxValue: Int): SeekBar = SeekBar(ui).apply {
        max = maxValue
        progressDrawable = KraftKit.brassRulerTrack(ui)
        thumb = KraftKit.brassThumb(ui)
        splitTrack = false
    }

    private fun sliderRow(
        label: String,
        valueView: TextView,
        bar: SeekBar,
        onChanged: (Int) -> Unit,
        onReleased: (Int) -> Unit
    ): LinearLayout {
        val d = KraftKit.dp(ui, 1)
        bar.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(seekBar: SeekBar?, progress: Int, fromUser: Boolean) = onChanged(progress)
            override fun onStartTrackingTouch(seekBar: SeekBar?) = Unit
            override fun onStopTrackingTouch(seekBar: SeekBar?) {
                if (seekBar != null) onReleased(seekBar.progress)
            }
        })
        return LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(0, d * 5, 0, d * 2)
            addView(LinearLayout(ui).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                addView(TextView(ui).apply {
                    text = label
                    textSize = 11.5f
                    setTextColor(KraftKit.ink(ui))
                }, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
                addView(valueView)
            })
            addView(bar, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = d * 2 })
        }
    }

    private companion object {
        val IMAGE_EXTENSIONS = setOf("png", "jpg", "jpeg")
        val PROJECTION_EXTENSIONS = setOf("schematic", "schem", "litematic", "bdx", "ibuild", "infinity", "png", "jpg", "jpeg")
    }
}
