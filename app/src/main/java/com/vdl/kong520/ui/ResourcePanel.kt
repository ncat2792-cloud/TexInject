package com.vdl.kong520.ui

import android.app.Activity
import android.app.Dialog
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.provider.OpenableColumns
import android.util.Log
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.Window
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.NativeHost
import com.vdl.kong520.bridge.nativeData
import com.vdl.kong520.resources.ResourceCleanup
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.util.concurrent.Executors

/** Activity-owned presentation for the native resource pack manager, hot reload, and branch services. */
internal class ResourcePanel(private val activity: Activity) {
    private val ui: Context = KraftScale.context(activity)
    private val main = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadExecutor()
    private val reloadOverlay = ResourceReloadOverlay(activity, ui)
    private val shake = PackPageShake(activity) { revealLoadedControl() }
    private var dialog: Dialog? = null
    private var loadedControlDialog: Dialog? = null
    private var loadedButton: TextView? = null
    private var loadedRevealed = false
    private var progress: TextView? = null
    private var closed = false
    private var busy = false
    private var libraryTicket: String? = null
    private var resourceTicket: String? = null
    private var reloadRequest: String? = null
    private var reloadFinishedAtMs: Long = 0L
    private var libraryDraft: MutableList<JSONObject>? = null
    private var initialEnabledIds: List<String> = emptyList()
    private val iconCache = HashMap<String, Bitmap?>()

    fun openResourcePackManager() {
        libraryDraft = null
        loadedRevealed = false
        reloadLibrary()
    }

    private fun revealLoadedControl() {
        if (closed || loadedRevealed) return
        loadedRevealed = true
        shake.listen(false)
        loadedButton?.visibility = View.VISIBLE
    }

    private fun reloadLibrary() = execute("正在读取资源包库…", false, {
        val catalog = nativeData(Native.query("library", "list"))
        val reloadInstalled = try { nativeData(Native.query("game", "reload")).optBoolean("installed", false) }
        catch (_: NativeFailure) { false }
        catalog.put("reloadInstalled", reloadInstalled)
        val rows = catalog.getJSONArray("rows")
        repeat(rows.length()) { index ->
            val pack = rows.getJSONObject(index)
            val key = packDirectory(pack)
            if (key !in iconCache) iconCache[key] = loadPackIcon(key)
        }
        catalog
    }, ::showLibrary)

    private fun packDirectory(pack: JSONObject): String =
        if (pack.optBoolean("main", false)) "active" else pack.optString("directory", "")

    private fun loadPackIcon(directoryName: String): Bitmap? {
        if (directoryName.isEmpty()) return null
        val icon = File(File(activity.dataDir, "infinitecz_resources/$directoryName"), "pack_icon.png")
        if (!icon.isFile || icon.length() > 8 * 1024 * 1024L) return null
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeFile(icon.path, bounds)
        val longest = maxOf(bounds.outWidth, bounds.outHeight)
        if (bounds.outWidth <= 0 || bounds.outHeight <= 0 || longest > 16384) return null
        var sample = 1
        while (longest / sample > 144) sample *= 2
        return BitmapFactory.decodeFile(icon.path, BitmapFactory.Options().apply { inSampleSize = sample })
    }

    private fun showLibrary(catalog: JSONObject) {
        val rows = catalog.getJSONArray("rows")
        val current = List(rows.length()) { rows.getJSONObject(it) }.associateBy { it.getString("id") }
        val packs = libraryDraft?.mapNotNull { previous ->
            current[previous.getString("id")]?.put("enabled", previous.getBoolean("enabled"))
        }?.toMutableList() ?: current.values.toMutableList()
        val retained = packs.map { it.getString("id") }.toSet()
        packs.addAll(current.values.filter { it.getString("id") !in retained })
        if (libraryDraft == null) initialEnabledIds = packs.filter { it.getBoolean("enabled") }.map { it.getString("id") }
        libraryDraft = packs
        val revision = catalog.getString("revision")
        val reloadInstalled = catalog.optBoolean("reloadInstalled", false)
        val display = ui.resources.displayMetrics
        val modalWidth = minOf(dp(900), (display.widthPixels * 0.94f).toInt())
        val wide = modalWidth >= dp(640)

        val content = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(18), dp(14), dp(18), dp(14))
            background = KraftKit.modalSurface(ui, seed = 317L)
        }
        val header = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        header.addView(TextView(ui).apply {
            text = "资源包管理"
            textSize = 19f
            typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
            setTextColor(KraftKit.ink(ui))
        }, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        val advButton = KraftDialog.button(ui, "全部加载资源控制", primary = false) {
            loadedControlDialog?.dismiss()
            loadedControlDialog = PackLoadedControlDialog.show(activity, ui, reloadInstalled,
                onApplyAndReload = { dialog?.dismiss(); reloadResourcePacks() },
                onMessage = ::message)
        }.apply { visibility = if (loadedRevealed) View.VISIBLE else View.GONE }
        loadedButton = advButton
        header.addView(advButton, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { marginEnd = dp(8) })
        header.addView(KraftDialog.button(ui, "添加资源包", primary = false) { chooseLibrarySource(revision, null) })
        content.addView(header)
        content.addView(TextView(ui).apply {
            text = "越靠上的资源包优先级越高。可以拖动或点箭头调整顺序。"
            textSize = 12f
            setTextColor(KraftKit.inkSecondary(ui))
            setPadding(0, dp(2), 0, dp(6))
        })
        content.addView(KraftKit.giltRule(ui), LinearLayout.LayoutParams(MATCH_PARENT, dp(1).coerceAtLeast(1)).apply {
            bottomMargin = dp(8)
        })

        val enabledBox = LinearLayout(ui).apply { orientation = LinearLayout.VERTICAL }
        val availableBox = LinearLayout(ui).apply { orientation = LinearLayout.VERTICAL }
        val statusText = TextView(ui).apply {
            textSize = 11.5f
            setTextColor(KraftKit.inkSecondary(ui))
            setPadding(0, dp(4), 0, dp(4))
        }
        val applyButton = KraftDialog.button(ui, if (reloadInstalled) "应用" else "保存并应用", primary = true) {}
        val saveButton = KraftDialog.button(ui, "下次启动应用", primary = false) {}

        fun render() {
            enabledBox.removeAllViews()
            availableBox.removeAllViews()
            val enabledList = packs.filter { it.getBoolean("enabled") }
            val changed = enabledList.map { it.getString("id") } != initialEnabledIds
            saveButton.isEnabled = changed
            saveButton.alpha = if (changed) 1f else 0.45f
            applyButton.isEnabled = reloadInstalled || changed
            applyButton.alpha = if (applyButton.isEnabled) 1f else 0.45f
            statusText.text = when {
                enabledList.isEmpty() -> "已停用全部资源包"
                changed -> "顺序已更改，点击「应用」热重载或「下次启动应用」保存"
                else -> "共 ${packs.size} 个资源包（已启用 ${enabledList.size} 个）"
            }
            for ((index, pack) in packs.withIndex()) {
                val target = if (pack.getBoolean("enabled")) enabledBox else availableBox
                target.addView(PackLibraryCard.build(
                    ui, packs, pack, index, enabledList.size, iconCache[packDirectory(pack)],
                    onUpdate = { id -> chooseLibrarySource(revision, id) },
                    onRender = ::render
                ), LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { bottomMargin = dp(6) })
            }
            if (enabledList.isEmpty()) enabledBox.addView(label("没有已启用的资源包"))
            if (enabledList.size == packs.size) availableBox.addView(label("没有可用的资源包"))
        }

        fun sectionHeader(title: String) = TextView(ui).apply {
            text = title
            textSize = 14f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.ink(ui))
            setPadding(0, dp(4), 0, dp(6))
        }
        val body: View = if (wide) {
            LinearLayout(ui).apply {
                orientation = LinearLayout.HORIZONTAL
                addView(LinearLayout(ui).apply {
                    orientation = LinearLayout.VERTICAL
                    addView(sectionHeader("已启用"))
                    addView(KraftKit.scrollView(ui).apply { addView(enabledBox) }, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
                }, LinearLayout.LayoutParams(0, MATCH_PARENT, 1f).apply { marginEnd = dp(8) })
                addView(LinearLayout(ui).apply {
                    orientation = LinearLayout.VERTICAL
                    addView(sectionHeader("可用"))
                    addView(KraftKit.scrollView(ui).apply { addView(availableBox) }, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
                }, LinearLayout.LayoutParams(0, MATCH_PARENT, 1f).apply { marginStart = dp(8) })
            }
        } else {
            KraftKit.scrollView(ui).apply {
                addView(LinearLayout(ui).apply {
                    orientation = LinearLayout.VERTICAL
                    addView(sectionHeader("已启用"))
                    addView(enabledBox)
                    addView(sectionHeader("可用"))
                    addView(availableBox)
                })
            }
        }
        content.addView(body, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
        content.addView(statusText, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))

        fun enabledIdsArray() = JSONArray(packs.filter { it.getBoolean("enabled") }.map { it.getString("id") })
        saveButton.setOnClickListener {
            execute("正在保存启用顺序…", false, {
                action("library", "save", JSONObject().put("revision", revision).put("enabled", enabledIdsArray()))
            }) { result ->
                message("资源包顺序已保存，下次启动游戏时应用")
                libraryDraft = null
                result.put("reloadInstalled", reloadInstalled)
                showLibrary(result)
            }
        }
        applyButton.setOnClickListener {
            val ids = enabledIdsArray()
            execute("正在保存启用顺序…", false, {
                action("library", "save", JSONObject().put("revision", revision).put("enabled", ids))
            }) {
                libraryDraft = null
                if (reloadInstalled) reloadResourcePacks() else message("资源包顺序已保存，下次启动游戏时应用")
            }
        }
        val footer = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.END or Gravity.CENTER_VERTICAL
            setPadding(0, dp(6), 0, 0)
        }
        footer.addView(KraftDialog.button(ui, "取消", primary = false) { dialog?.dismiss() })
        footer.addView(saveButton, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { marginStart = dp(8) })
        footer.addView(applyButton, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { marginStart = dp(8) })
        content.addView(footer, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))

        render()
        dialog?.dismiss()
        val modal = object : Dialog(ui) {
            override fun onWindowFocusChanged(hasFocus: Boolean) {
                super.onWindowFocusChanged(hasFocus)
                shake.listen(hasFocus && !closed && !loadedRevealed && isShowing)
            }
        }.apply {
            requestWindowFeature(Window.FEATURE_NO_TITLE)
            setContentView(content)
            setOnDismissListener { shake.listen(false) }
            show()
            window?.apply {
                setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
                setLayout(modalWidth, minOf(dp(560), (display.heightPixels * 0.92f).toInt()))
            }
        }
        dialog = modal
        shake.listen(!closed && !loadedRevealed)
    }

    fun reloadResourcePacks() {
        if (busy) { message("资源操作正在进行"); return }
        dialog?.dismiss()
        dialog = null
        worker.execute {
            val result = try { action("game", "reloadResources") }
            catch (error: NativeFailure) {
                main.post { reloadOverlay.showError(error.message ?: "无法启动资源重载") }
                null
            }
            if (result != null) {
                main.post {
                    reloadRequest = result.getString("request")
                    reloadFinishedAtMs = 0L
                    busy = true
                    reloadOverlay.show {
                        reloadRequest?.let { req -> action("game", "cancelReload", JSONObject().put("request", req)) }
                    }
                    main.post(reloadPoll)
                }
            }
        }
    }

    private val reloadPoll = object : Runnable {
        override fun run() {
            val request = reloadRequest ?: return
            if (closed) return
            val result = try { nativeData(Native.query("game", "reload")) }
            catch (error: NativeFailure) { finishReload(error.message ?: "读取资源重载状态失败", failed = true); return }
            if (result.getString("request") != request) { finishReload("资源重载任务已变更", failed = true); return }
            val state = result.getString("state")
            val reason = result.optString("reason", "")
            if (!result.getBoolean("busy")) {
                if (state == "finished" && !result.optBoolean("menuReload", false)) {
                    val nowMs = android.os.SystemClock.elapsedRealtime()
                    if (reloadFinishedAtMs == 0L) reloadFinishedAtMs = nowMs
                    if (result.optInt("sceneFrames", 0) < 2 && nowMs - reloadFinishedAtMs < 1500L) {
                        reloadOverlay.update(state, result.optInt("refreshedCategories", 0),
                            result.optInt("rebuiltAtlasMask", 0), true, reason)
                        main.postDelayed(this, 100)
                        return
                    }
                }
                val failed = state != "finished"
                val text = when {
                    state == "finished" -> "资源重载完成"
                    state == "cancelled" -> "资源重载已取消"
                    reason == "native_resource_stack_held_by_world" ->
                        "当前世界占用资源栈，请返回主菜单后立即应用或选择「下次启动应用」"
                    else -> "资源重载失败 $reason"
                }
                finishReload(text, failed = failed)
                return
            }
            reloadOverlay.update(state, result.optInt("refreshedCategories", 0),
                result.optInt("rebuiltAtlasMask", 0), result.optBoolean("finishCompleted", false), reason)
            main.postDelayed(this, 200)
        }
    }

    private fun finishReload(text: String, failed: Boolean) {
        busy = false
        reloadRequest = null
        reloadFinishedAtMs = 0L
        if (failed) reloadOverlay.showError(text)
        else { reloadOverlay.dismiss(); message(text) }
    }

    private fun chooseLibrarySource(revision: String, updateId: String?) {
        KraftDialog.items(ui, "选择资源包来源", arrayOf("netease 文件夹", "浏览设备文件"), onSelected = { index ->
            if (index == 0) {
                execute("正在读取 ZIP 和 MCPACK…", false, { nativeData(Native.query("library", "archives")) }) { result ->
                    val files = result.getJSONArray("files")
                    val content = sheet("选择资源包")
                    if (files.length() == 0) content.addView(label("netease 文件夹没有 ZIP 或 MCPACK 文件"))
                    repeat(files.length()) { position ->
                        val name = files.getJSONObject(position).getString("name")
                        button(content, name) {
                            importLibrary(JSONObject().put("revision", revision).put("name", name)
                                .apply { updateId?.let { put("updateId", it) } }, null)
                        }
                    }
                    show(content)
                }
            } else {
                PackLibraryDocumentPicker.show(activity) { result ->
                    if (!closed) result.fold({ uri ->
                        uri?.let {
                            importLibrary(JSONObject().put("revision", revision)
                                .apply { updateId?.let { put("updateId", it) } }, uri)
                        }
                    }, { message(it.message ?: "文件选择失败") })
                }
            }
        }).show()
    }

    private fun importLibrary(arguments: JSONObject, document: Uri?) {
        if (busy) { message("资源操作正在进行"); return }
        val ticket = try { action("library", "beginImport").getString("ticket") }
        catch (error: NativeFailure) { message(error.message ?: "导入启动失败"); return }
        libraryTicket = ticket
        arguments.put("ticket", ticket)
        execute("正在导入资源包…", false, {
            if (document == null) action("library", "import", arguments)
            else {
                val resolver = ui.contentResolver
                resolver.query(document, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use {
                    if (it.moveToFirst()) arguments.put("displayName", it.getString(0))
                }
                val descriptor = resolver.openFileDescriptor(document, "r") ?: throw IOException("无法打开所选文件")
                descriptor.use { action("library", "importDocument", arguments.put("descriptor", it.fd)) }
            }
        }) { result ->
            libraryTicket = null
            if (result.getString("status") == "confirmUpdate") {
                arguments.put("updateId", result.getString("updateId")).put("confirmSha256", result.getString("sha256"))
                KraftDialog.message(context = ui, title = "更新 ${result.getString("name")}",
                    message = "导入更新后可在资源包管理中应用。", positive = "导入更新",
                    onPositive = { importLibrary(arguments, document) }, negative = "取消",
                    onNegative = ::reloadLibrary, onCancel = ::reloadLibrary).show()
            } else {
                message(when (result.getString("status")) {
                    "duplicate" -> "资源包已存在"
                    "updated" -> "资源包更新已导入"
                    else -> "资源包已导入"
                })
                reloadLibrary()
            }
        }
    }

    fun loadMaterial() = execute("正在读取材质目录…", false, { nativeData(Native.query("resource", "archives")) }) { result ->
        val files = result.getJSONArray("files")
        val content = sheet("选择材质文件")
        if (files.length() == 0) content.addView(label("netease/ 中暂无 ZIP 或 encrypted 文件"))
        repeat(files.length()) { index ->
            val file = files.getJSONObject(index)
            val name = file.getString("name")
            button(content, "$name · ${file.getLong("sizeBytes") / 1024} KiB") {
                execute("正在加载材质…", true, { ticket ->
                    action("resource", "loadArchive", JSONObject().put("name", name).put("ticket", ticket))
                }) { message("材质加载完成") }
            }
        }
        show(content)
    }

    fun extractMaterial() = execute("正在解压材质…", true, { ticket ->
        action("resource", "applyCache", JSONObject().put("ticket", ticket))
    }) { message("材质解压完成") }

    fun deleteEN() = execute("正在执行清理操作...", false, {
        val ticket = action("resource", "begin").getString("ticket")
        val names = try {
            ResourceCleanup.conflicts(action("resource", "conflicts", JSONObject().put("ticket", ticket)))
        } catch (error: NativeFailure) {
            if (!error.code.startsWith("zip_") && error.code !in setOf("archive_cipher", "resource_io")) throw error
            Log.w("InfiniteTexture", "生成动态清理规则异常", error)
            emptySet()
        } finally { action("resource", "cancel", JSONObject().put("ticket", ticket)) }
        ResourceCleanup.configure(ui)
        ResourceCleanup.clean(ui, NativeHost.config.cleanRules, names)
        JSONObject()
    }) { message("清理完成") }

    internal fun showRemotePicker(title: String, emptyText: String, loadNames: () -> JSONObject,
        downloadAt: (Int, String) -> JSONObject) = execute("正在读取资源列表…", false, { loadNames() }) { result ->
        val names = result.getJSONArray("names")
        val content = sheet(title)
        if (names.length() == 0) content.addView(label(emptyText))
        repeat(names.length()) { index ->
            val name = names.getString(index)
            button(content, name) {
                execute("正在下载 $name…", true, { ticket -> downloadAt(index, ticket) }) { message("资源包已部署") }
            }
        }
        show(content)
    }

    private fun execute(title: String, resource: Boolean, work: (String) -> JSONObject, complete: (JSONObject) -> Unit) {
        if (busy) { message("资源操作正在进行"); return }
        val ticket = if (resource) {
            try { action("resource", "begin").getString("ticket") }
            catch (error: NativeFailure) { message(error.message ?: "资源任务启动失败"); return }
        } else ""
        resourceTicket = ticket.takeIf { resource }
        val importing = libraryTicket
        busy = true
        val content = sheet(title)
        progress = label("")
        content.addView(progress)
        if (resource) button(content, "取消") { action("resource", "cancel", JSONObject().put("ticket", ticket)) }
        libraryTicket?.let { t -> button(content, "取消") { action("library", "cancelImport", JSONObject().put("ticket", t)) } }
        show(content, cancellable = false)
        if (resource) main.post(poll)
        worker.execute {
            val result = runCatching { work(ticket).also { if (resource) ResourceCleanup.afterDeployment(ui, it) } }
            if (resource) action("resource", "cancel", JSONObject().put("ticket", ticket))
            importing?.let { action("library", "cancelImport", JSONObject().put("ticket", it)) }
            main.post {
                main.removeCallbacks(poll)
                busy = false; progress = null; libraryTicket = null; resourceTicket = null
                dialog?.dismiss(); dialog = null
                if (!closed) result.fold(complete) {
                    message(it.message ?: "资源操作失败")
                    if (importing != null) reloadLibrary()
                }
            }
        }
    }

    private val poll = object : Runnable {
        override fun run() {
            val state = nativeData(Native.query("resource", "status"))
            val total = state.optLong("total", -1)
            progress?.text = buildString {
                append(when (state.getString("phase")) {
                    "copying" -> "正在复制材质"; "downloading" -> "正在下载"; "verifying" -> "正在校验"
                    "decoding" -> "正在解密"; "extracting" -> "正在解压"; "retrying" -> "正在重试"
                    else -> "正在准备资源"
                })
                if (total > 0) append(" ${state.optLong("current") * 100 / total}%")
            }
            main.postDelayed(this, 250)
        }
    }

    private fun sheet(title: String) = LinearLayout(ui).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(dp(22), dp(18), dp(22), dp(18))
        background = KraftKit.modalSurface(ui, seed = 317L)
        addView(label(title).apply { textSize = 18f; typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD) })
        addView(KraftKit.giltRule(ui), LinearLayout.LayoutParams(MATCH_PARENT, dp(2)).apply { topMargin = dp(4); bottomMargin = dp(8) })
    }

    private fun label(text: String) = TextView(ui).apply {
        this.text = text; setTextColor(KraftKit.ink(ui)); setPadding(0, dp(6), 0, dp(6))
    }

    private fun button(parent: LinearLayout, title: String, onClick: () -> Unit) {
        val btn = KraftDialog.button(ui, title, primary = false, onClick = onClick)
        parent.addView(btn, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { topMargin = dp(6); rightMargin = dp(6) })
    }

    private fun show(content: LinearLayout, cancellable: Boolean = true) {
        dialog?.dismiss()
        dialog = Dialog(ui).apply {
            requestWindowFeature(Window.FEATURE_NO_TITLE)
            setContentView(KraftKit.scrollView(ui).apply { addView(content) })
            setCancelable(cancellable)
            show()
            KraftDialog.styleWindow(ui, this, widthFraction = 0.88f, maxWidthDp = 460)
        }
    }

    private fun action(id: String, name: String, arguments: JSONObject = JSONObject()) =
        nativeData(Native.action(id, name, arguments.toString()))
    private fun message(text: String) { KraftToast.show(activity, text, KraftToast.LONG_MS) }
    private fun dp(value: Int) = (value * ui.resources.displayMetrics.density).toInt()

    fun close() {
        closed = true
        shake.listen(false)
        PackLibraryDocumentPicker.cancel(activity)
        libraryTicket?.let { action("library", "cancelImport", JSONObject().put("ticket", it)) }
        resourceTicket?.let { action("resource", "cancel", JSONObject().put("ticket", it)) }
        reloadRequest?.let { action("game", "cancelReload", JSONObject().put("request", it)) }
        main.removeCallbacksAndMessages(null)
        worker.shutdownNow()
        reloadOverlay.dismiss()
        loadedControlDialog?.dismiss()
        loadedControlDialog = null
        dialog?.dismiss()
        dialog = null
    }
}
