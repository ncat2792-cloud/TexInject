package com.vdl.kong520.ui

import android.app.Activity
import android.content.Context
import android.app.Dialog
import android.graphics.Typeface
import android.os.Handler
import android.os.Looper
import android.provider.OpenableColumns
import android.view.Window
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.nativeData
import com.vdl.kong520.settings.SettingsStore
import org.json.JSONObject
import java.io.IOException
import java.util.concurrent.Executors

internal class ScriptsPanel(private val activity: Activity) {
    private val ui: Context = KraftScale.context(activity)
    private val main = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadExecutor()
    private var dialog: Dialog? = null
    private var prompt: Dialog? = null
    private var rows: LinearLayout? = null
    private var status: TextView? = null
    private var lastRows = ""
    private var importTicket: String? = null
    private var closed = false
    private val settings = SettingsStore.open(ui)
    private var quick: ScriptsQuickWindow? = null

    init {
        if (settings.scriptQuickWindow) showQuickWindow()
    }

    fun show() {
        dialog?.dismiss()
        val content = column().apply {
            setPadding(dp(20), dp(16), dp(20), dp(14))
            background = KraftKit.modalSurface(ui, seed = 337L)
        }
        content.addView(label("本地脚本").apply {
            textSize = 18f
            typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
        })
        content.addView(KraftKit.giltRule(ui), LinearLayout.LayoutParams(-1, dp(2)).apply { bottomMargin = dp(8) })
        val imports = LinearLayout(ui)
        button(imports, "导入脚本") { importLocalScript() }
        button(imports, "从链接下载", ::downloadPrompt)
        content.addView(imports)
        button(content, if (quick == null) "开启快捷悬浮窗" else "关闭快捷悬浮窗") {
            val enabled = quick == null
            settings.setScriptQuickWindow(enabled)
            if (enabled) showQuickWindow() else { quick!!.close(); quick = null }
            show()
        }
        status = label("").also(content::addView)
        rows = column()
        content.addView(KraftKit.scrollView(ui).apply { addView(rows) }, LinearLayout.LayoutParams(-1, 0, 1f))
        button(content, "关闭") { dialog?.dismiss() }
        lastRows = ""
        dialog = Dialog(ui).apply {
            requestWindowFeature(Window.FEATURE_NO_TITLE)
            setContentView(content)
            setOnDismissListener { main.removeCallbacks(refresh) }
            show()
            val display = ui.resources.displayMetrics
            KraftDialog.styleWindow(ui, this, widthFraction = 0.9f, maxWidthDp = 480,
                height = minOf(dp(480), display.heightPixels * 9 / 10))
        }
        main.post(refresh)
    }

    private val refresh = object : Runnable {
        override fun run() {
            background({ nativeData(Native.query("scripts", "status")) }, failed = { error ->
                if (dialog?.isShowing == true) {
                    status!!.text = error.message ?: "脚本状态读取失败"
                    main.postDelayed(this, 500)
                }
            }) { snapshot ->
                if (dialog?.isShowing == true) {
                    render(snapshot)
                    main.postDelayed(this, 500)
                }
            }
        }
    }

    private fun render(snapshot: JSONObject) {
        status!!.text = when (snapshot.getString("importState")) {
            "picking" -> "正在导入…"
            "imported" -> "已导入 ${snapshot.getString("importDetail")}"
            "error" -> snapshot.getString("importDetail")
            else -> ""
        }
        val scripts = snapshot.getJSONArray("scripts")
        val current = scripts.toString()
        if (current == lastRows) return
        lastRows = current
        val content = rows!!
        content.removeAllViews()
        if (scripts.length() == 0) content.addView(label("还没有已导入的脚本"))
        repeat(scripts.length()) { index ->
            val script = scripts.getJSONObject(index)
            val name = script.getString("name")
            val phase = script.getString("state")
            val active = phase == "running" || phase == "stopping"
            val phaseLabel = when (phase) {
                "running" -> "运行中"
                "stopping" -> "正在停止"
                "finished" -> "已完成"
                "stopped" -> "已停止"
                "error" -> "执行失败"
                else -> "已导入"
            }
            val row = LinearLayout(ui)
            row.addView(label("$name\n$phaseLabel"), LinearLayout.LayoutParams(0, -2, 1f))
            button(row, if (active) "停止" else "运行") {
                command(if (active) "stop" else "start", name)
            }.isEnabled = phase != "stopping"
            if (!active) button(row, "删除") {
                prompt = KraftDialog.message(
                    context = ui,
                    title = "删除 $name",
                    message = "同时删除该脚本的文件和设置。",
                    positive = "删除",
                    onPositive = { command("remove", name) },
                    negative = "取消"
                ).also { it.show() }
            }
            content.addView(row)
            val detail = script.getString("error").ifEmpty { script.getString("log") }
            if (detail.isNotEmpty()) content.addView(label(detail).apply { setTextIsSelectable(true) })
        }
    }

    private fun command(name: String, filename: String) {
        background({ action(name, JSONObject().put("name", filename)) }) {
            if (!it.getBoolean("accepted")) message("操作未受理")
        }
    }

    private fun beginImport(): String? = try {
        action("beginImport").getString("ticket").also { importTicket = it }
    } catch (error: NativeFailure) {
        message(error.message ?: "导入启动失败")
        null
    }

    fun importLocalScript(): Boolean = scheduleImport { ticket ->
        background({ nativeData(Native.query("scripts", "sources")) }, failed = {
            cancelImport(ticket)
            message(it.message ?: "脚本来源读取失败")
        }) { sources ->
            val files = sources.getJSONArray("files")
            val names = Array(files.length()) { files.getJSONObject(it).getString("name") }
            prompt = KraftDialog.items(
                context = ui,
                title = "导入脚本",
                items = names + "浏览设备文件",
                onSelected = { index ->
                    if (index == names.size) chooseDocument(ticket)
                    else installSource(ticket, names[index])
                },
                negative = "取消",
                onCancel = { cancelImport(ticket) }
            ).also { it.show() }
        }
    }

    fun importLocalScriptFile(name: String): Boolean = scheduleImport { installSource(it, name) }

    fun importRemoteScript(name: String, url: String): Boolean = scheduleImport { ticket ->
        background({ action("download", JSONObject().put("ticket", ticket).put("name", name).put("url", url)) },
            importing = ticket) { message("脚本已导入") }
    }

    private fun scheduleImport(start: (String) -> Unit): Boolean {
        val ticket = try { action("beginImport").getString("ticket") } catch (_: NativeFailure) { return false }
        main.post {
            if (closed) cancelImport(ticket)
            else {
                importTicket = ticket
                start(ticket)
            }
        }
        return true
    }

    private fun installSource(ticket: String, name: String) {
        background({ action("installSource", JSONObject().put("ticket", ticket).put("name", name)) },
            importing = ticket) { message("脚本已导入") }
    }

    private fun chooseDocument(ticket: String) {
        PackLibraryDocumentPicker.show(activity) { result ->
            result.fold({ uri ->
                if (uri == null) cancelImport(ticket)
                else background({
                    val resolver = ui.contentResolver
                    val name = resolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use {
                        if (it.moveToFirst()) it.getString(0) else null
                    } ?: throw IOException("所选文件没有文件名")
                    val descriptor = resolver.openFileDescriptor(uri, "r") ?: throw IOException("无法打开所选文件")
                    descriptor.use {
                        action("installDocument", JSONObject().put("ticket", ticket).put("name", name).put("descriptor", it.fd))
                    }
                }, importing = ticket) { message("脚本已导入") }
            }, {
                cancelImport(ticket)
                message(it.message ?: "文件选择失败")
            })
        }
    }

    private fun downloadPrompt() {
        val content = column()
        fun input(hintText: String) = EditText(ui).apply {
            hint = hintText; isSingleLine = true
            setTextColor(KraftKit.ink(ui)); setHintTextColor(KraftKit.inkMuted(ui))
            KraftKit.styleInput(this); setPadding(dp(10), dp(8), dp(10), dp(8))
        }
        val name = input("文件名.js")
        val url = input("HTTPS 脚本链接")
        content.addView(name)
        content.addView(url, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dp(8) })
        prompt = KraftDialog.build(
            context = ui,
            title = "下载脚本",
            body = content,
            actions = listOf(
                KraftDialog.Action("取消", primary = false),
                KraftDialog.Action("下载", primary = true, autoDismiss = false) { modal, _ ->
                    val ticket = beginImport() ?: return@Action
                    val filename = name.text.toString()
                    val address = url.text.toString()
                    modal.dismiss()
                    val progress = KraftDialog.message(
                        context = ui,
                        title = "正在下载脚本…",
                        message = "正在通过安全通道下载 $filename",
                        positive = "取消",
                        onPositive = { cancelImport(ticket) },
                        onCancel = { cancelImport(ticket) }
                    ).also { it.show() }
                    prompt = progress
                    background({ action("download", JSONObject().put("ticket", ticket)
                        .put("name", filename).put("url", address)) }, importing = ticket) {
                        message("脚本已导入")
                    }
                }
            )
        ).also { it.show() }
    }

    private fun cancelImport(ticket: String) {
        action("cancelImport", JSONObject().put("ticket", ticket))
        if (importTicket == ticket) importTicket = null
    }

    private fun background(work: () -> JSONObject, importing: String? = null,
        failed: (Throwable) -> Unit = { message(it.message ?: "脚本操作失败") }, complete: (JSONObject) -> Unit) {
        worker.execute {
            val result = try {
                Result.success(work())
            } catch (error: NativeFailure) {
                Result.failure(error)
            } catch (error: IOException) {
                Result.failure(error)
            } catch (error: IllegalStateException) {
                Result.failure(error)
            } catch (error: SecurityException) {
                Result.failure(error)
            }
            if (importing != null && result.isFailure) action("cancelImport", JSONObject().put("ticket", importing))
            main.post {
                if (closed) return@post
                if (importing != null && importTicket == importing) {
                    importTicket = null
                    prompt?.dismiss()
                    prompt = null
                }
                result.fold(complete, failed)
            }
        }
    }

    private fun action(name: String, arguments: JSONObject = JSONObject()) =
        nativeData(Native.action("scripts", name, arguments.toString()))

    private fun column() = LinearLayout(ui).apply { orientation = LinearLayout.VERTICAL }
    private fun label(value: String) = TextView(ui).apply {
        text = value
        setTextColor(KraftSurface.title(ui))
        setPadding(0, dp(8), 0, dp(8))
    }
    private fun button(parent: LinearLayout, title: String, action: () -> Unit) =
        KraftDialog.button(ui, title, primary = false, onClick = action).also {
            parent.addView(it, LinearLayout.LayoutParams(-2, -2).apply { topMargin = dp(6); rightMargin = dp(6) })
        }
    private fun message(value: String) { KraftToast.show(activity, value, KraftToast.LONG_MS) }
    private fun dp(value: Int) = (value * ui.resources.displayMetrics.density).toInt()

    private fun showQuickWindow() {
        quick = ScriptsQuickWindow(activity, worker, ::command).also { it.show() }
    }

    fun close() {
        closed = true
        PackLibraryDocumentPicker.cancel(activity)
        action("close")
        importTicket = null
        main.removeCallbacksAndMessages(null)
        quick?.close()
        quick = null
        worker.shutdownNow()
        prompt?.dismiss()
        prompt = null
        dialog?.dismiss()
        dialog = null
    }
}
