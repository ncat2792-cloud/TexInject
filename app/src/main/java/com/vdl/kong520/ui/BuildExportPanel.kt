package com.vdl.kong520.ui

import android.app.Activity
import android.content.Context
import android.app.Dialog
import android.os.Handler
import android.os.Looper
import android.text.Editable
import android.text.TextWatcher
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.feature.FeatureRegistry
import org.json.JSONObject
import java.io.IOException
import java.util.concurrent.Executor
import kotlin.math.abs

/** Legacy-aligned two-pane Build Export panel writing directly to fixed `files/netease/` directory. */
internal class BuildExportPanel(
    private val activity: Activity,
    private val worker: Executor,
    private val message: (String) -> Unit
) {
    private val ui: Context = KraftScale.context(activity)
    private val main = Handler(Looper.getMainLooper())

    fun open(): Dialog {
        val d = KraftKit.dp(ui, 1)
        val formats = listOf("infinity", "ibuild", "schematic", "litematic", "bdx")
        val formatLabels = listOf("INFINITY", "IBUILD", "SCHEMATIC", "LITEMATIC", "BDX")
        var formatIndex = 0
        var capturedFormat = "infinity"
        var polling = false
        var autoSavePending = false
        var busy = false
        val buttons = mutableListOf<TextView>()

        val nameInput = BuildPanelKit.inputField(ui, "输出文件名（默认 building）", "building")
        val pathPreview = TextView(ui).apply {
            textSize = 11f
            setTextColor(KraftKit.inkMuted(ui))
            setPadding(0, d * 5, 0, 0)
        }
        val boundsSummary = TextView(ui).apply {
            textSize = 12f
            setTextColor(KraftKit.ink(ui))
            setLineSpacing(d * 3f, 1f)
        }
        val exportStatus = TextView(ui).apply {
            text = "等待选区导出"
            textSize = 12f
            setTextColor(KraftKit.inkSecondary(ui))
            setLineSpacing(d * 3f, 1f)
        }

        lateinit var workspace: BuildPanelKit.Workspace
        lateinit var cornerA: BuildPanelKit.XyzFields
        lateinit var cornerB: BuildPanelKit.XyzFields
        lateinit var saveButton: TextView
        lateinit var pollExport: () -> Unit

        fun extensionFor(format: String): String = when (format) {
            "infinity" -> "infinity"
            "schematic" -> "schematic"
            "litematic" -> "litematic"
            "bdx" -> "bdx"
            else -> "IBuild"
        }

        fun updatePathPreview() {
            val base = nameInput.text.toString().trim().ifEmpty { "building" }
            val ext = extensionFor(formats[formatIndex])
            val dirText = try {
                NeteaseFileDirectory.resolve(ui).absolutePath
            } catch (_: IOException) {
                "files/netease"
            }
            val fileName = if (base.endsWith(".$ext", ignoreCase = true)) base else "$base.$ext"
            pathPreview.text = "输出目录：$dirText/$fileName"
        }

        fun updateBoundsSummary() {
            val a = cornerA.readOrNull()
            val b = cornerB.readOrNull()
            if (a == null || b == null) {
                boundsSummary.text = "请填写角点 A 和角点 B 的整数坐标。\n支持分块流式导出，体素上限 1,000,000,000（跨未加载区块将自动使用临时常加载区）。"
                boundsSummary.setTextColor(KraftKit.inkSecondary(ui))
                return
            }
            val sx = abs(b.x.toLong() - a.x.toLong()) + 1L
            val sy = abs(b.y.toLong() - a.y.toLong()) + 1L
            val sz = abs(b.z.toLong() - a.z.toLong()) + 1L
            val overLimit = sx > MAX_VOXELS || sy > MAX_VOXELS / sx || sz > MAX_VOXELS / (sx * sy)
            val volumeText = if (overLimit) "> $MAX_VOXELS" else (sx * sy * sz).toString()
            boundsSummary.text = "选区尺寸：$sx × $sy × $sz\n体素总数：$volumeText / $MAX_VOXELS" +
                if (overLimit) "\n超出体素上限，请缩小选区" else "\n选区有效，可直接导出至 files/netease/"
            boundsSummary.setTextColor(if (overLimit) KraftKit.vermilion(ui) else KraftKit.ink(ui))
        }

        fun setControlsEnabled(enabled: Boolean) {
            buttons.forEach { it.isEnabled = enabled; it.alpha = if (enabled) 1f else 0.5f }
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

        fun writeReadyExport() {
            val base = nameInput.text.toString().trim().ifEmpty { "building" }
            val ext = extensionFor(capturedFormat)
            busy = true
            setControlsEnabled(false)
            worker.execute {
                val written = try {
                    val target = NeteaseFileDirectory.resolveOutputFile(ui, base, ext)
                    FeatureRegistry.action("building", "writeWorldExportFile",
                        JSONObject().put("path", target.absolutePath))
                    Result.success(target)
                } catch (error: NativeFailure) {
                    Result.failure(error)
                } catch (error: IOException) {
                    Result.failure(error)
                } catch (error: SecurityException) {
                    Result.failure(error)
                }
                activity.runOnUiThread {
                    busy = false
                    if (!workspace.dialog.isShowing) return@runOnUiThread
                    setControlsEnabled(true)
                    written.onSuccess { file ->
                        exportStatus.text = "导出完成并已写入：\n${file.absolutePath}\n大小：${NeteaseFileDirectory.formatSize(file.length())}"
                        workspace.badge.text = "已导出"
                        message("建筑已导出至 ${file.name}")
                    }.onFailure {
                        exportStatus.text = it.message ?: "写入文件失败"
                        message(it.message ?: "写入文件失败")
                    }
                }
            }
        }

        fun renderExport(state: JSONObject) {
            val phase = state.optString("state", "idle")
            capturedFormat = state.optString("format", formats[formatIndex])
            val completed = state.optLong("completed")
            val total = state.optLong("total")
            val nonAir = state.optLong("nonAirBlocks", 0L)
            val err = state.optString("error")
            val phaseLabel = when (phase) {
                "capturing" -> "采集中"
                "ready" -> "采集完成"
                "cancelled" -> "已取消"
                "failed" -> "失败"
                else -> "空闲"
            }
            workspace.badge.text = phaseLabel
            exportStatus.text = buildString {
                append("状态：$phaseLabel · 格式 ${capturedFormat.uppercase()}\n进度：$completed / $total · 有效方块 $nonAir")
                if (err.isNotEmpty()) append("\n错误：$err")
            }
            saveButton.isEnabled = !busy && phase == "ready"
            saveButton.alpha = if (saveButton.isEnabled) 1f else 0.5f
            if (phase == "capturing") {
                if (!polling && workspace.dialog.isShowing) {
                    polling = true
                    main.postDelayed({ pollExport() }, 350L)
                }
                return
            }
            polling = false
            if (phase == "ready" && autoSavePending) {
                autoSavePending = false
                writeReadyExport()
            } else if (phase != "ready") {
                autoSavePending = false
            }
        }

        pollExport = {
            if (workspace.dialog.isShowing && polling) {
                worker.execute {
                    val result = attempt { FeatureRegistry.query("building", "worldExport") }
                    activity.runOnUiThread {
                        if (!workspace.dialog.isShowing || !polling) return@runOnUiThread
                        result.onSuccess { state ->
                            renderExport(state)
                            if (polling) main.postDelayed({ pollExport() }, 350L)
                        }.onFailure {
                            polling = false
                            autoSavePending = false
                            exportStatus.text = it.message ?: "查询导出进度失败"
                        }
                    }
                }
            }
        }

        workspace = BuildPanelKit.createWorkspace(
            activity = activity,
            eyebrow = "建筑工具 · 固定输出目录 files/netease/",
            title = "建筑导出",
            subtitle = "框选已加载区块内的建筑并直接导出至 files/netease/",
            seed = 449L,
            onShow = {
                updatePathPreview()
                updateBoundsSummary()
                worker.execute {
                    val result = attempt { FeatureRegistry.query("building", "worldExport") }
                    activity.runOnUiThread {
                        if (!workspace.dialog.isShowing) return@runOnUiThread
                        result.onSuccess(::renderExport).onFailure { exportStatus.text = it.message ?: "读取失败" }
                    }
                }
            },
            onDismiss = {
                polling = false
                autoSavePending = false
                main.removeCallbacksAndMessages(null)
            }
        )

        val fileCard = BuildPanelKit.sectionCard(ui, "01", "输出文件名与格式").apply {
            addView(nameInput)
            val (formatBar, _) = BuildPanelKit.choiceBar(ui, formatLabels, formatIndex) { idx ->
                formatIndex = idx
                updatePathPreview()
            }
            BuildPanelKit.addSpacer(this, formatBar, 6)
            addView(pathPreview)
        }
        workspace.leftColumn.addView(fileCard)

        cornerA = BuildPanelKit.xyzFields(ui, 0, 64, 0, "将角点 A 设为玩家当前位置") {
            NeteaseFileDirectory.queryPlayerPosition(worker, { pos ->
                if (!workspace.dialog.isShowing) return@queryPlayerPosition
                cornerA.set(pos)
                updateBoundsSummary()
            }, message)
        }
        val cardA = BuildPanelKit.sectionCard(ui, "02", "角点 A").apply { addView(cornerA.container) }
        BuildPanelKit.addSpacer(workspace.leftColumn, cardA, 8)

        cornerB = BuildPanelKit.xyzFields(ui, 15, 79, 15, "将角点 B 设为玩家当前位置") {
            NeteaseFileDirectory.queryPlayerPosition(worker, { pos ->
                if (!workspace.dialog.isShowing) return@queryPlayerPosition
                cornerB.set(pos)
                updateBoundsSummary()
            }, message)
        }
        val cardB = BuildPanelKit.sectionCard(ui, "03", "角点 B").apply { addView(cornerB.container) }
        BuildPanelKit.addSpacer(workspace.leftColumn, cardB, 8)

        val boundsWatcher = object : TextWatcher {
            override fun afterTextChanged(s: Editable?) = updateBoundsSummary()
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) = Unit
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) = Unit
        }
        listOf(cornerA.x, cornerA.y, cornerA.z, cornerB.x, cornerB.y, cornerB.z).forEach { it.addTextChangedListener(boundsWatcher) }
        nameInput.addTextChangedListener(object : TextWatcher {
            override fun afterTextChanged(s: Editable?) = updatePathPreview()
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) = Unit
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) = Unit
        })

        workspace.rightColumn.addView(BuildPanelKit.sectionCard(ui, "选区", "范围与体素统计", recessed = true).apply {
            addView(boundsSummary)
        })
        BuildPanelKit.addSpacer(workspace.rightColumn,
            BuildPanelKit.sectionCard(ui, "状态", "导出进度与路径", recessed = true).apply { addView(exportStatus) }, 8)

        val cancelBtn = BuildPanelKit.footerButton(ui, "取消导出", primary = false) {
            polling = false
            autoSavePending = false
            busy = true
            setControlsEnabled(false)
            worker.execute {
                val res = attempt { FeatureRegistry.action("building", "cancelWorldExport") }
                activity.runOnUiThread {
                    busy = false
                    if (!workspace.dialog.isShowing) return@runOnUiThread
                    setControlsEnabled(true)
                    res.onSuccess(::renderExport).onFailure { exportStatus.text = it.message ?: "取消失败" }
                }
            }
        }
        saveButton = BuildPanelKit.footerButton(ui, "保存至 files/netease/", primary = false) { writeReadyExport() }
        val startBtn = BuildPanelKit.footerButton(ui, "开始导出", primary = true) {
            val a = cornerA.readOrNull()
            val b = cornerB.readOrNull()
            if (a == null || b == null) {
                message("请填写完整的角点 A 与角点 B 坐标")
                return@footerButton
            }
            val args = JSONObject()
                .put("minX", minOf(a.x, b.x)).put("maxX", maxOf(a.x, b.x))
                .put("minY", minOf(a.y, b.y)).put("maxY", maxOf(a.y, b.y))
                .put("minZ", minOf(a.z, b.z)).put("maxZ", maxOf(a.z, b.z))
                .put("format", formats[formatIndex])
            autoSavePending = true
            busy = true
            setControlsEnabled(false)
            worker.execute {
                val res = attempt { FeatureRegistry.action("building", "beginWorldExport", args) }
                activity.runOnUiThread {
                    busy = false
                    if (!workspace.dialog.isShowing) return@runOnUiThread
                    setControlsEnabled(true)
                    res.onSuccess(::renderExport).onFailure {
                        autoSavePending = false
                        exportStatus.text = it.message ?: "启动导出失败"
                        message(it.message ?: "启动导出失败")
                    }
                }
            }
        }
        buttons += listOf(cancelBtn, saveButton, startBtn)
        listOf(cancelBtn, saveButton, startBtn).forEachIndexed { idx, btn ->
            workspace.footer.addView(btn, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply {
                if (idx > 0) marginStart = d * 6
            })
        }
        return workspace.dialog
    }

    private companion object {
        const val MAX_VOXELS = 1_000_000_000L
    }
}
