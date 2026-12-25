package com.vdl.kong520.ui

import android.app.Activity
import android.content.Context
import android.app.Dialog
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.text.Editable
import android.text.TextWatcher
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

/** Two-pane Command Music panel reading MIDI from `files/netease/` and writing `.json`/`.bdx` outputs there. */
internal class MusicPanel(
    private val activity: Activity,
    private val worker: Executor,
    private val message: (String) -> Unit,
    private val initialFile: File? = null
) {
    private val ui: Context = KraftScale.context(activity)
    private val main = Handler(Looper.getMainLooper())

    fun open(): Dialog {
        val d = KraftKit.dp(ui, 1)
        var musicReady = false
        var playbackState = "idle"
        var busy = false
        var polling = false
        var picker: Dialog? = null
        val generalButtons = mutableListOf<TextView>()

        val fileSummary = TextView(ui).apply {
            text = "从 files/netease/ 选择标准 .mid / .midi 文件。"
            textSize = 12f
            setTextColor(KraftKit.inkSecondary(ui))
            setLineSpacing(d * 2f, 1f)
        }
        val outputName = BuildPanelKit.inputField(ui, "导出文件名（默认 music_plan）", "music_plan")
        val pathHint = TextView(ui).apply {
            textSize = 11f
            setTextColor(KraftKit.inkMuted(ui))
            setPadding(0, d * 5, 0, 0)
        }
        val planStatus = TextView(ui).apply {
            text = "尚未载入 MIDI 音乐"
            textSize = 12f
            setTextColor(KraftKit.ink(ui))
            setLineSpacing(d * 3f, 1f)
        }
        val preview = TextView(ui).apply {
            text = ""
            textSize = 11f
            setTextColor(KraftKit.inkSecondary(ui))
            setLineSpacing(d * 2f, 1f)
            setPadding(0, d * 5, 0, 0)
        }
        val playbackStatus = TextView(ui).apply {
            text = "播放空闲"
            textSize = 12f
            setTextColor(KraftKit.inkSecondary(ui))
            setLineSpacing(d * 3f, 1f)
        }

        lateinit var workspace: BuildPanelKit.Workspace
        lateinit var xyz: BuildPanelKit.XyzFields
        lateinit var saveJsonBtn: TextView
        lateinit var saveBdxBtn: TextView
        lateinit var loadLayoutBtn: TextView
        lateinit var buildNowBtn: TextView
        lateinit var startBtn: TextView
        lateinit var stopBtn: TextView
        lateinit var pollPlayback: () -> Unit

        fun updatePathHint() {
            val base = outputName.text.toString().trim().ifEmpty { "music_plan" }
            val dirText = try {
                NeteaseFileDirectory.resolve(ui).absolutePath
            } catch (_: IOException) {
                "files/netease"
            }
            pathHint.text = "输出目录：$dirText/$base.{json,bdx}"
        }

        fun updateButtons() {
            generalButtons.forEach { it.isEnabled = !busy; it.alpha = if (it.isEnabled) 1f else 0.5f }
            listOf(saveJsonBtn, saveBdxBtn, loadLayoutBtn, buildNowBtn).forEach { btn ->
                btn.isEnabled = !busy && musicReady
                btn.alpha = if (btn.isEnabled) 1f else 0.5f
            }
            startBtn.isEnabled = !busy && musicReady && playbackState != "running"
            startBtn.alpha = if (startBtn.isEnabled) 1f else 0.5f
            stopBtn.isEnabled = !busy && playbackState == "running"
            stopBtn.alpha = if (stopBtn.isEnabled) 1f else 0.5f
        }

        fun stateName(state: String): String = when (state) {
            "running" -> "播放中"
            "finished" -> "已完成"
            "cancelled" -> "已停止"
            "failed" -> "失败"
            else -> "空闲"
        }

        fun renderPlan(state: JSONObject) {
            musicReady = state.optBoolean("ready", false)
            if (!musicReady) {
                workspace.badge.text = "未载入"
                planStatus.text = "尚未载入 MIDI 音乐"
                preview.text = ""
                updateButtons()
                return
            }
            val source = state.getJSONObject("source")
            val generated = state.getJSONObject("generated")
            val ticks = generated.getString("durationTicks").toLong()
            val seconds = ticks.toDouble() / generated.getInt("ticksPerSecond")
            workspace.badge.text = "${source.getInt("notes")} 音符"
            planStatus.text = String.format(Locale.ROOT, "%d 个音符 · %d 条命令 · %.2f 秒",
                source.getInt("notes"), generated.getInt("commandCount"), seconds)
            val rows = state.getJSONArray("sample")
            preview.text = buildString {
                repeat(rows.length()) { index ->
                    val row = rows.getJSONObject(index)
                    if (index != 0) append('\n')
                    append("${row.getString("tick")} tick · ${row.getString("sound")}")
                }
            }
            updateButtons()
        }

        fun renderPlayback(state: JSONObject) {
            playbackState = state.getString("state")
            val err = state.getString("error")
            val suffix = if (err.isEmpty()) "" else "\n错误：$err"
            playbackStatus.text = "状态：${stateName(playbackState)} · ${state.getLong("submitted")}/${state.getLong("total")} 条\n" +
                "进度：${state.getString("elapsedTicks").toLong()} / ${state.getString("durationTicks").toLong()} tick$suffix"
            updateButtons()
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

        fun run(work: () -> JSONObject, complete: (JSONObject) -> Unit) {
            if (busy) return
            busy = true
            updateButtons()
            worker.execute {
                val res = attempt(work)
                activity.runOnUiThread {
                    busy = false
                    if (!workspace.dialog.isShowing) return@runOnUiThread
                    updateButtons()
                    res.onSuccess(complete).onFailure {
                        planStatus.text = it.message ?: "操作失败"
                        message(it.message ?: "操作失败")
                    }
                }
            }
        }

        pollPlayback = {
            if (workspace.dialog.isShowing && polling) {
                worker.execute {
                    val res = attempt { FeatureRegistry.query("building", "musicPlayback") }
                    activity.runOnUiThread {
                        if (!workspace.dialog.isShowing || !polling) return@runOnUiThread
                        res.onSuccess { state ->
                            renderPlayback(state)
                            if (playbackState == "running") main.postDelayed({ pollPlayback() }, 350L)
                            else polling = false
                        }.onFailure {
                            polling = false
                            playbackStatus.text = it.message ?: "查询播放状态失败"
                        }
                    }
                }
            }
        }

        fun beginPolling() {
            if (!workspace.dialog.isShowing || polling || playbackState != "running") return
            polling = true
            pollPlayback()
        }

        fun originOrError(): JSONObject? {
            val pos = xyz.readOrNull()
            if (pos == null) {
                message("请输入完整的整数 X/Y/Z 命令位置")
                return null
            }
            return JSONObject().put("x", pos.x).put("y", pos.y).put("z", pos.z)
        }

        fun loadMidiFile(file: File) {
            val origin = originOrError() ?: return
            fileSummary.text = "当前文件：${file.name} (${NeteaseFileDirectory.formatSize(file.length())})"
            outputName.setText(file.nameWithoutExtension.ifBlank { "music_plan" })
            run({ loadFile(file, origin) }) { state ->
                renderPlan(state)
                message("已载入 MIDI：${file.name}")
            }
        }

        fun loadMidiUri(uri: Uri) {
            val origin = originOrError() ?: return
            val name = try { NeteaseFileDirectory.displayName(activity, uri) } catch (_: IOException) { "music.mid" }
            fileSummary.text = "当前文件：$name"
            outputName.setText(name.substringBeforeLast('.').ifBlank { "music_plan" })
            run({ loadUri(uri, origin) }) { state ->
                renderPlan(state)
                message("已载入 MIDI：$name")
            }
        }

        fun exportMusic(action: String, extension: String, label: String) {
            val base = outputName.text.toString().trim().ifEmpty { "music_plan" }
            run({
                val output = arrayOfNulls<ByteBuffer>(1)
                nativeData(Native.actionBinary("building", action, "{}", ByteBuffer.allocateDirect(0), output))
                val written = NeteaseFileDirectory.writeOutput(ui, base, extension, checkNotNull(output[0]))
                JSONObject().put("savedPath", written.absolutePath)
            }) { info ->
                message("$label 已保存：${info.getString("savedPath")}")
            }
        }

        workspace = BuildPanelKit.createWorkspace(
            activity = activity,
            eyebrow = "建筑工具 · 固定目录 files/netease/",
            title = "命令音乐",
            subtitle = "从 files/netease/ 读取 MIDI，播放命令音乐或导出命令计划与 BDX 布局",
            seed = 463L,
            onShow = {
                updatePathHint()
                updateButtons()
                if (initialFile != null) {
                    loadMidiFile(initialFile)
                    return@createWorkspace
                }
                worker.execute {
                    val plan = attempt { FeatureRegistry.query("building", "music") }
                    val playback = attempt { FeatureRegistry.query("building", "musicPlayback") }
                    activity.runOnUiThread {
                        if (!workspace.dialog.isShowing) return@runOnUiThread
                        plan.onSuccess(::renderPlan).onFailure { planStatus.text = it.message ?: "读取失败" }
                        playback.onSuccess { state ->
                            renderPlayback(state)
                            beginPolling()
                        }.onFailure { playbackStatus.text = it.message ?: "读取失败" }
                    }
                }
            },
            onDismiss = {
                polling = false
                picker?.dismiss()
                main.removeCallbacksAndMessages(null)
            }
        )

        val sourceCard = BuildPanelKit.sectionCard(ui, "01", "MIDI 文件与导出名").apply {
            addView(fileSummary)
            val pickBtn = BuildPanelKit.compactButton(ui, "选择 files/netease/ MIDI", primary = false) {
                picker?.dismiss()
                picker = NeteaseFileDirectory.showPicker(
                    activity = activity,
                    title = "选择 MIDI 文件",
                    subtitle = "来自 files/netease/ · .mid / .midi",
                    extensions = MIDI_EXTENSIONS,
                    fallbackMime = "*/*",
                    onFile = ::loadMidiFile,
                    onUri = ::loadMidiUri
                )
            }
            generalButtons += pickBtn
            BuildPanelKit.addSpacer(this, pickBtn, 6)
            BuildPanelKit.addSpacer(this, outputName, 8)
            addView(pathHint)
        }
        workspace.leftColumn.addView(sourceCard)
        outputName.addTextChangedListener(object : TextWatcher {
            override fun afterTextChanged(s: Editable?) = updatePathHint()
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) = Unit
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) = Unit
        })

        xyz = BuildPanelKit.xyzFields(ui, 0, 64, 0, "使用玩家当前位置") {
            NeteaseFileDirectory.queryPlayerPosition(worker, { pos ->
                if (!workspace.dialog.isShowing) return@queryPlayerPosition
                xyz.set(pos)
            }, message)
        }
        BuildPanelKit.addSpacer(workspace.leftColumn,
            BuildPanelKit.sectionCard(ui, "02", "命令生成原点").apply { addView(xyz.container) }, 8)

        workspace.rightColumn.addView(BuildPanelKit.sectionCard(ui, "乐谱", "解析结果与样例命令", recessed = true).apply {
            addView(planStatus)
            addView(preview)
        })
        BuildPanelKit.addSpacer(workspace.rightColumn,
            BuildPanelKit.sectionCard(ui, "播放", "实时播放状态", recessed = true).apply {
                addView(playbackStatus)
            }, 8)

        val clearBtn = BuildPanelKit.footerButton(ui, "清除", primary = false) {
            run({ FeatureRegistry.action("building", "clearMusic") }) { state ->
                renderPlan(state)
                polling = false
                playbackStatus.text = "播放空闲"
            }
        }
        saveJsonBtn = BuildPanelKit.footerButton(ui, "保存计划", primary = false) {
            exportMusic("saveMusic", "json", "命令音乐计划")
        }
        saveBdxBtn = BuildPanelKit.footerButton(ui, "保存布局", primary = false) {
            exportMusic("saveMusicLayout", "bdx", "命令方块布局")
        }
        loadLayoutBtn = BuildPanelKit.footerButton(ui, "载入建筑", primary = false) {
            run({ FeatureRegistry.action("building", "loadMusicLayout") }) { state ->
                val count = state.getString("totalBlocks")
                message("已将 $count 格命令方块布局载入建筑工具，可直接投影或施工")
            }
        }
        buildNowBtn = BuildPanelKit.footerButton(ui, "导入施工", primary = true) {
            val origin = originOrError() ?: return@footerButton
            run({
                val doc = FeatureRegistry.action("building", "loadMusicLayout")
                val args = JSONObject()
                    .put("revision", doc.getString("revision"))
                    .put("anchor", "coordinates")
                    .put("x", origin.getInt("x"))
                    .put("y", origin.getInt("y"))
                    .put("z", origin.getInt("z"))
                    .put("blocksPerSecond", 5000)
                    .put("rotateX", 0)
                    .put("rotateY", 0)
                FeatureRegistry.action("building", "build", args)
            }) {
                workspace.dialog.dismiss()
                BuildImportProgressOverlay.show(activity, worker, outputName.text.toString().trim().ifEmpty { "命令音乐布局" }, pixelArt = false)
            }
        }
        stopBtn = BuildPanelKit.footerButton(ui, "停止播放", primary = false) {
            run({ FeatureRegistry.action("building", "stopMusic") }) { state ->
                polling = false
                main.removeCallbacksAndMessages(null)
                renderPlayback(state)
            }
        }
        startBtn = BuildPanelKit.footerButton(ui, "开始播放", primary = false) {
            run({ FeatureRegistry.action("building", "startMusic") }) { state ->
                renderPlayback(state)
                beginPolling()
            }
        }
        generalButtons += clearBtn
        listOf(clearBtn, saveJsonBtn, saveBdxBtn, loadLayoutBtn, buildNowBtn, stopBtn, startBtn).forEachIndexed { idx, btn ->
            workspace.footer.addView(btn, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply {
                if (idx > 0) marginStart = d * 6
            })
        }
        return workspace.dialog
    }

    private fun loadFile(file: File, origin: JSONObject): JSONObject {
        val limits = nativeData(Native.query("building", "musicLimits"))
        lateinit var response: JSONObject
        NeteaseFileDirectory.withFileBuffer(file, limits.getLong("maximumBytes")) { buffer ->
            response = nativeData(Native.actionBinary("building", "loadMusic", origin.toString(), buffer,
                arrayOfNulls<ByteBuffer>(1)))
        }
        return response
    }

    private fun loadUri(uri: Uri, origin: JSONObject): JSONObject {
        val limits = nativeData(Native.query("building", "musicLimits"))
        lateinit var response: JSONObject
        NeteaseFileDirectory.withUriBuffer(activity, uri, limits.getLong("maximumBytes"), "music-") { buffer ->
            response = nativeData(Native.actionBinary("building", "loadMusic", origin.toString(), buffer,
                arrayOfNulls<ByteBuffer>(1)))
        }
        return response
    }

    private companion object {
        val MIDI_EXTENSIONS = setOf("mid", "midi")
    }
}
