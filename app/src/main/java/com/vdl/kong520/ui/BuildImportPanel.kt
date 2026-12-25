package com.vdl.kong520.ui

import android.app.Activity
import android.content.Context
import android.app.Dialog
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.nativeData
import com.vdl.kong520.feature.FeatureRegistry
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.nio.ByteBuffer
import java.util.Locale
import java.util.concurrent.Executor

/** Legacy-aligned two-pane Build Import panel reading from fixed `files/netease/` directory. */
internal class BuildImportPanel(
    private val activity: Activity,
    private val worker: Executor,
    private val openMusicWithFile: (File) -> Unit,
    private val message: (String) -> Unit
) {
    private val ui: Context = KraftScale.context(activity)
    private val main = Handler(Looper.getMainLooper())

    fun open(): Dialog {
        val d = KraftKit.dp(ui, 1)
        val rotateAngles = listOf(0, 90, 180, 270)
        val rotateLabels = listOf("0°", "90°", "180°", "270°")
        var revision: String? = null
        var loadedFormat: String? = null
        var loadedName: String? = null
        var usePlayerAnchor = true
        var rotateXIndex = 0
        var rotateYIndex = 0
        var syncingUi = false
        var busy = false
        var polling = false
        var picker: Dialog? = null
        val actionViews = mutableListOf<TextView>()

        val fileSummary = TextView(ui).apply {
            text = "未选择文件（默认浏览 files/netease/）"
            textSize = 12f
            setTextColor(KraftKit.inkSecondary(ui))
            setLineSpacing(d * 2f, 1f)
        }
        val docStatus = TextView(ui).apply {
            text = "正在读取当前建筑状态…"
            textSize = 12f
            setTextColor(KraftKit.ink(ui))
            setLineSpacing(d * 3f, 1f)
        }
        val execStatus = TextView(ui).apply {
            text = "施工空闲"
            textSize = 12f
            setTextColor(KraftKit.inkSecondary(ui))
            setLineSpacing(d * 3f, 1f)
        }
        val speedInput = BuildPanelKit.inputField(ui, "1..200000 方块/秒", "20", numeric = true, signed = false)

        lateinit var workspace: BuildPanelKit.Workspace
        lateinit var pollExecution: () -> Unit
        lateinit var xyz: BuildPanelKit.XyzFields
        lateinit var setRotateXUi: (Int) -> Unit
        lateinit var setRotateYUi: (Int) -> Unit
        lateinit var startButton: TextView
        lateinit var resumeButton: TextView
        lateinit var undoButton: TextView
        lateinit var cancelButton: TextView

        fun setControlsEnabled(enabled: Boolean) {
            actionViews.forEach { it.isEnabled = enabled; it.alpha = if (enabled) 1f else 0.5f }
        }

        fun renderDoc(state: JSONObject) {
            syncingUi = true
            try {
                revision = state.getString("revision")
                rotateXIndex = rotateAngles.indexOf(state.optInt("rotateX", 0)).coerceAtLeast(0)
                rotateYIndex = rotateAngles.indexOf(state.optInt("rotateY", 0)).coerceAtLeast(0)
                setRotateXUi(rotateXIndex)
                setRotateYUi(rotateYIndex)
                if (!state.optBoolean("ready", false)) {
                    loadedFormat = null
                    loadedName = null
                    workspace.badge.text = "待载入"
                    fileSummary.text = "未选择文件（默认浏览 files/netease/）"
                } else {
                    loadedFormat = state.getString("format")
                    loadedName = state.getString("name")
                    workspace.badge.text = "${state.getString("totalBlocks")} 格"
                    fileSummary.text = "已载入：${loadedName} (${loadedFormat?.uppercase(Locale.ROOT)})"
                    val bps = state.optInt("blocksPerSecond", 20)
                    if (speedInput.text.isNullOrBlank()) speedInput.setText(bps.toString())
                }
                docStatus.text = BuildPanelKit.describeDocument(state)
            } finally {
                syncingUi = false
            }
        }

        fun renderExec(state: JSONObject) {
            val phase = state.optString("state", "idle")
            val phaseText = when (phase) {
                "capturing" -> "采集撤销快照中"
                "running" -> "施工中"
                "waiting" -> "等待指令确认"
                "completed" -> "施工完成"
                "cancelled" -> "已取消"
                "failed" -> "失败"
                "uncertain" -> "状态待确认"
                else -> "空闲"
            }
            val resume = when {
                state.optBoolean("persistedResume") -> "断点已保存"
                state.optBoolean("resumable") -> "可恢复"
                else -> "无断点"
            }
            val undo = when {
                state.optBoolean("undoPersisted") -> "撤销已保存"
                state.optBoolean("undoReady") -> "可撤销"
                else -> "无撤销"
            }
            val errors = listOf(state.optString("error"), state.optString("resumeError"), state.optString("undoError"))
                .filter { it.isNotEmpty() }.joinToString("\n")
            val regionCount = state.optLong("regionCount", 0L)
            val regionTag = if (regionCount > 0L) " · 区域 ${state.optLong("regionIndex")}/$regionCount" else ""
            val progress = "进度：$phaseText$regionTag · ${state.optLong("confirmed")}/${state.optLong("total")} · " +
                "${state.optLong("blocksPerSecond")} 方块/秒\n恢复：$resume · 撤销：$undo"
            execStatus.text = if (errors.isEmpty()) progress else "$progress\n$errors"
            val active = phase == "running" || phase == "waiting" || phase == "capturing"
            if (active && !polling && workspace.dialog.isShowing) {
                polling = true
                main.postDelayed({ pollExecution() }, 350L)
            } else if (!active) {
                polling = false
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

        fun run(work: () -> JSONObject, onDone: (JSONObject) -> Unit) {
            if (busy) return
            busy = true
            setControlsEnabled(false)
            worker.execute {
                val result = attempt(work)
                activity.runOnUiThread {
                    busy = false
                    if (!workspace.dialog.isShowing) return@runOnUiThread
                    setControlsEnabled(true)
                    result.onSuccess(onDone).onFailure {
                        execStatus.text = it.message ?: "操作失败"
                        message(it.message ?: "操作失败")
                    }
                }
            }
        }

        pollExecution = {
            if (workspace.dialog.isShowing && polling) {
                worker.execute {
                    val result = attempt { FeatureRegistry.query("building", "execution") }
                    activity.runOnUiThread {
                        if (!workspace.dialog.isShowing || !polling) return@runOnUiThread
                        result.onSuccess { state ->
                            renderExec(state)
                            if (polling) main.postDelayed({ pollExecution() }, 350L)
                        }.onFailure {
                            polling = false
                            execStatus.text = it.message ?: "查询施工状态失败"
                        }
                    }
                }
            }
        }

        fun loadFile(file: File) {
            val ext = file.extension.lowercase(Locale.ROOT)
            if (ext == "mid" || ext == "midi") {
                docStatus.text = "正在编译 MIDI 命令方块布局 ${file.name}…"
                BuildImportProgressOverlay.show(activity, worker, file.name, pixelArt = false, parsingOnly = true)
                run({
                    val origin = try {
                        val pos = FeatureRegistry.query("building", "playerPosition")
                        JSONObject().put("x", pos.getInt("x")).put("y", pos.getInt("y")).put("z", pos.getInt("z"))
                    } catch (_: NativeFailure) {
                        JSONObject().put("x", 0).put("y", 64).put("z", 0)
                    }
                    val limits = nativeData(Native.query("building", "musicLimits"))
                    NeteaseFileDirectory.withFileBuffer(file, limits.getLong("maximumBytes")) { buf ->
                        nativeData(Native.actionBinary("building", "loadMusic", origin.toString(), buf, arrayOfNulls<ByteBuffer>(1)))
                    }
                    FeatureRegistry.action("building", "loadMusicLayout")
                }) { state ->
                    BuildImportProgressOverlay.hide()
                    renderDoc(state)
                }
                return
            }
            docStatus.text = "正在解析 ${file.name}…"
            BuildImportProgressOverlay.show(activity, worker, file.name, pixelArt = false, parsingOnly = true)
            run({ BuildPanelKit.loadBuildingFile(activity, file) }) { state ->
                BuildImportProgressOverlay.hide()
                renderDoc(state)
            }
        }

        fun loadUri(uri: Uri) {
            docStatus.text = "正在解析建筑文件…"
            BuildImportProgressOverlay.show(activity, worker, null, pixelArt = false, parsingOnly = true)
            run({ BuildPanelKit.loadBuildingUri(activity, uri) }) { state ->
                BuildImportProgressOverlay.hide()
                renderDoc(state)
            }
        }

        workspace = BuildPanelKit.createWorkspace(
            activity = activity,
            eyebrow = "建筑工具 · 固定目录 files/netease/",
            title = "建筑导入",
            subtitle = "从 files/netease/ 浏览建筑或 MIDI 文件并控制自动施工",
            seed = 443L,
            onShow = {
                worker.execute {
                    val doc = attempt { FeatureRegistry.query("building") }
                    val exec = attempt { FeatureRegistry.query("building", "execution") }
                    activity.runOnUiThread {
                        if (!workspace.dialog.isShowing) return@runOnUiThread
                        doc.onSuccess(::renderDoc).onFailure { docStatus.text = it.message ?: "读取失败" }
                        exec.onSuccess(::renderExec).onFailure { execStatus.text = it.message ?: "读取失败" }
                    }
                }
            },
            onDismiss = {
                polling = false
                picker?.dismiss()
                main.removeCallbacksAndMessages(null)
            }
        )

        val sourceCard = BuildPanelKit.sectionCard(ui, "01", "来源文件").apply {
            addView(fileSummary)
            val chooseBtn = BuildPanelKit.compactButton(ui, "选择 files/netease/ 文件", primary = false) {
                picker?.dismiss()
                picker = NeteaseFileDirectory.showPicker(
                    activity = activity,
                    title = "选择建筑或 MIDI 文件",
                    subtitle = "来自 files/netease/ · schematic / schem / litematic / bdx / ibuild / infinity / mid",
                    extensions = IMPORT_EXTENSIONS,
                    fallbackMime = "*/*",
                    onFile = ::loadFile,
                    onUri = ::loadUri
                )
            }
            actionViews += chooseBtn
            BuildPanelKit.addSpacer(this, chooseBtn, 6)
        }
        workspace.leftColumn.addView(sourceCard)

        val anchorCard = BuildPanelKit.sectionCard(ui, "02", "导入位置与施工速度")
        val (anchorChoice, _) = BuildPanelKit.choiceBar(ui, listOf("玩家脚下", "指定坐标"), 0) { idx ->
            usePlayerAnchor = idx == 0
            xyz.container.visibility = if (usePlayerAnchor) View.GONE else View.VISIBLE
        }
        anchorCard.addView(anchorChoice)
        xyz = BuildPanelKit.xyzFields(ui, 0, 64, 0, "使用玩家当前位置") {
            NeteaseFileDirectory.queryPlayerPosition(worker, { pos ->
                if (!workspace.dialog.isShowing) return@queryPlayerPosition
                xyz.set(pos)
            }, message)
        }
        xyz.container.visibility = View.GONE
        BuildPanelKit.addSpacer(anchorCard, xyz.container, 6)
        fun pushRotation(key: String, angle: Int) {
            if (syncingUi) return
            worker.execute {
                val res = attempt { FeatureRegistry.action("building", "configure", JSONObject().put(key, angle)) }
                activity.runOnUiThread {
                    if (!workspace.dialog.isShowing) return@runOnUiThread
                    res.onSuccess { state ->
                        revision = state.getString("revision")
                        docStatus.text = BuildPanelKit.describeDocument(state)
                    }.onFailure { message(it.message ?: "更新旋转设置失败") }
                }
            }
        }
        anchorCard.addView(TextView(ui).apply {
            text = "X 轴旋转"
            textSize = 11f
            setTextColor(KraftKit.inkMuted(ui))
            setPadding(0, d * 8, 0, d * 4)
        })
        val (rotXBar, rotXUpdater) = BuildPanelKit.choiceBar(ui, rotateLabels, 0) { idx ->
            rotateXIndex = idx
            pushRotation("rotateX", rotateAngles[idx])
        }
        setRotateXUi = rotXUpdater
        anchorCard.addView(rotXBar)
        anchorCard.addView(TextView(ui).apply {
            text = "Y 轴旋转"
            textSize = 11f
            setTextColor(KraftKit.inkMuted(ui))
            setPadding(0, d * 6, 0, d * 4)
        })
        val (rotYBar, rotYUpdater) = BuildPanelKit.choiceBar(ui, rotateLabels, 0) { idx ->
            rotateYIndex = idx
            pushRotation("rotateY", rotateAngles[idx])
        }
        setRotateYUi = rotYUpdater
        anchorCard.addView(rotYBar)
        anchorCard.addView(TextView(ui).apply {
            text = "施工速度（1–200000 方块/秒）"
            textSize = 11f
            setTextColor(KraftKit.inkMuted(ui))
            setPadding(0, d * 8, 0, d * 3)
        })
        anchorCard.addView(speedInput)
        BuildPanelKit.addSpacer(workspace.leftColumn, anchorCard, 8)

        val summaryCard = BuildPanelKit.sectionCard(ui, "摘要", "当前结构与材料", recessed = true).apply {
            addView(docStatus)
            val row = LinearLayout(ui).apply { orientation = LinearLayout.HORIZONTAL }
            val materialsBtn = BuildPanelKit.compactButton(ui, "材料映射") {
                BuildPanelKit.showMaterialsDialog(activity, worker, message)
            }
            val saveCopyBtn = BuildPanelKit.compactButton(ui, "另存至 files/netease/") {
                val expected = revision ?: return@compactButton
                val ext = loadedFormat ?: return@compactButton
                val baseName = (loadedName ?: "building").substringBeforeLast('.')
                run({
                    val target = NeteaseFileDirectory.resolveOutputFile(ui, baseName, ext)
                    val args = JSONObject()
                        .put("revision", expected)
                        .put("format", ext)
                        .put("path", target.absolutePath)
                    FeatureRegistry.action("building", "saveFile", args)
                    JSONObject().put("savedPath", target.absolutePath)
                }) { info ->
                    message("已保存：${info.getString("savedPath")}")
                }
            }
            actionViews += materialsBtn
            actionViews += saveCopyBtn
            row.addView(materialsBtn, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
            row.addView(saveCopyBtn, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginStart = d * 6 })
            BuildPanelKit.addSpacer(this, row, 8)
        }
        workspace.rightColumn.addView(summaryCard)

        val progressCard = BuildPanelKit.sectionCard(ui, "进度", "施工状态与断点", recessed = true).apply {
            addView(execStatus)
        }
        BuildPanelKit.addSpacer(workspace.rightColumn, progressCard, 8)

        val clearButton = BuildPanelKit.footerButton(ui, "清除", primary = false) {
            run({ FeatureRegistry.action("building", "clear") }) { state ->
                renderDoc(state)
                execStatus.text = "建筑与投影已清除"
            }
        }
        cancelButton = BuildPanelKit.footerButton(ui, "取消施工", primary = false) {
            run({ FeatureRegistry.action("building", "cancelExecution") }, ::renderExec)
        }
        undoButton = BuildPanelKit.footerButton(ui, "撤销上次", primary = false) {
            run({ FeatureRegistry.action("building", "undoExecution") }, ::renderExec)
        }
        resumeButton = BuildPanelKit.footerButton(ui, "恢复施工", primary = false) {
            run({ FeatureRegistry.action("building", "resumeExecution") }) { state ->
                renderExec(state)
                workspace.dialog.dismiss()
                BuildImportProgressOverlay.show(activity, worker, loadedName, pixelArt = false)
            }
        }
        startButton = BuildPanelKit.footerButton(ui, "开始导入", primary = true) {
            val expected = revision
            if (expected == null || loadedFormat == null) {
                message("请先选择建筑文件")
                return@footerButton
            }
            val rate = speedInput.text.toString().trim().toIntOrNull()
            if (rate == null || rate !in 1..200000) {
                KraftToast.rejectInput(activity, speedInput, "请输入 1..200000")
                return@footerButton
            }
            val args = JSONObject()
                .put("revision", expected)
                .put("blocksPerSecond", rate)
                .put("rotateX", rotateAngles[rotateXIndex])
                .put("rotateY", rotateAngles[rotateYIndex])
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
            run({ FeatureRegistry.action("building", "build", args) }) { state ->
                renderExec(state)
                workspace.dialog.dismiss()
                BuildImportProgressOverlay.show(activity, worker, loadedName, pixelArt = false)
            }
        }
        val footerButtons = listOf(clearButton, cancelButton, undoButton, resumeButton, startButton)
        actionViews += footerButtons
        footerButtons.forEachIndexed { idx, btn ->
            workspace.footer.addView(btn, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply {
                if (idx > 0) marginStart = d * 6
            })
        }
        return workspace.dialog
    }

    private companion object {
        val IMPORT_EXTENSIONS = setOf("schematic", "schem", "litematic", "bdx", "ibuild", "infinity", "mid", "midi")
    }
}
