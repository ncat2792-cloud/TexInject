package com.vdl.kong520.ui

import android.app.Activity
import android.app.Dialog
import android.content.Context
import android.graphics.Typeface
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.provider.OpenableColumns
import android.text.TextUtils
import android.view.Gravity
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.feature.FeatureRegistry
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.nio.ByteBuffer
import java.nio.channels.FileChannel
import java.util.Locale
import java.util.concurrent.Executor

internal data class PlayerBlockPos(val x: Int, val y: Int, val z: Int)

/** Fixed host storage root (`files/netease/`) and in-game file browser shared by building tools. */
internal object NeteaseFileDirectory {
    private val main = Handler(Looper.getMainLooper())

    fun resolve(context: Context): File {
        val externalRoot = context.applicationContext.getExternalFilesDir(null)
            ?: throw IOException("宿主外部存储目录不可用")
        return File(externalRoot, "netease")
    }

    fun ensure(context: Context): File {
        val dir = resolve(context)
        if (!dir.exists() && !dir.mkdirs()) throw IOException("无法创建目录 ${dir.absolutePath}")
        if (!dir.isDirectory) throw IOException("目标路径不是目录 ${dir.absolutePath}")
        return dir
    }

    fun listFiles(context: Context, extensions: Set<String>): List<File> {
        val dir = ensure(context)
        val entries = dir.listFiles() ?: return emptyList()
        return entries
            .filter { file ->
                file.isFile && file.length() > 0L &&
                    file.extension.lowercase(Locale.ROOT) in extensions
            }
            .sortedBy { it.name.lowercase(Locale.ROOT) }
    }

    fun formatSize(bytes: Long): String = when {
        bytes >= 1024L * 1024L -> String.format(Locale.ROOT, "%.2f MB", bytes / (1024.0 * 1024.0))
        bytes >= 1024L -> String.format(Locale.ROOT, "%.1f KB", bytes / 1024.0)
        else -> "$bytes B"
    }

    fun showPicker(
        activity: Activity,
        title: String,
        subtitle: String,
        extensions: Set<String>,
        fallbackMime: String,
        onFile: (File) -> Unit,
        onUri: (Uri) -> Unit
    ): Dialog {
        val ui = KraftScale.context(activity)
        val d = KraftKit.dp(ui, 1)
        val dir = try {
            ensure(ui)
        } catch (_: IOException) {
            null
        }
        val listHost = LinearLayout(ui).apply { orientation = LinearLayout.VERTICAL }
        val pathHint = TextView(ui).apply {
            text = if (dir != null) "$subtitle\n目录：${dir.absolutePath}" else "$subtitle\n目录不可用"
            textSize = 11f
            setTextColor(KraftKit.inkMuted(ui))
            setPadding(0, 0, 0, d * 8)
        }
        lateinit var modal: Dialog

        fun populate() {
            listHost.removeAllViews()
            val files = try {
                listFiles(ui, extensions)
            } catch (error: IOException) {
                listHost.addView(emptyNotice(ui, error.message ?: "无法读取目录"))
                return
            }
            if (files.isEmpty()) {
                val hint = if (dir != null) {
                    "files/netease/ 目录下暂无可用文件。\n请将文件放入：\n${dir.absolutePath}\n或点击下方“系统文件”从其他路径选择。"
                } else {
                    "宿主外部存储目录不可用，请点击下方“系统文件”选择。"
                }
                listHost.addView(emptyNotice(ui, hint))
                return
            }
            files.forEachIndexed { index, file ->
                listHost.addView(fileRow(ui, file) {
                    modal.dismiss()
                    onFile(file)
                }, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply {
                    if (index > 0) topMargin = d * 6
                })
            }
        }

        val container = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            addView(pathHint)
            addView(KraftKit.scrollView(ui).apply {
                isVerticalScrollBarEnabled = true
                overScrollMode = android.view.View.OVER_SCROLL_NEVER
                addView(listHost, android.widget.FrameLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
            }, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
        }
        populate()
        modal = KraftDialog.build(
            context = ui,
            title = title,
            body = container,
            actions = listOf(
                KraftDialog.Action("刷新", primary = false, autoDismiss = false) { _, _ -> populate() },
                KraftDialog.Action("系统文件…", primary = false, autoDismiss = true) { _, _ ->
                    PackLibraryDocumentPicker.show(activity, fallbackMime) { result ->
                        result.getOrNull()?.let(onUri)
                    }
                },
                KraftDialog.Action("关闭", primary = false)
            ),
            widthFraction = 0.88f,
            maxWidthDp = 560
        )
        modal.show()
        return modal
    }

    fun resolveOutputFile(context: Context, rawBaseName: String, extension: String): File {
        val base = rawBaseName.trim()
        if (base.isEmpty() || base.contains('/') || base.contains('\\') || base.contains("..")) {
            throw IOException("文件名无效，不能包含路径分隔符或 ..")
        }
        val dir = ensure(context)
        val suffix = ".$extension"
        val fileName = if (base.endsWith(suffix, ignoreCase = true)) base else "$base$suffix"
        return File(dir, fileName)
    }

    fun writeOutput(context: Context, rawBaseName: String, extension: String, buffer: ByteBuffer): File {
        val target = resolveOutputFile(context, rawBaseName, extension)
        val copy = buffer.duplicate()
        FileOutputStream(target).channel.use { channel ->
            while (copy.hasRemaining()) channel.write(copy)
        }
        return target
    }

    fun displayName(activity: Activity, uri: Uri): String {
        activity.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null).use { cursor ->
            if (cursor == null || !cursor.moveToFirst()) throw IOException("无法读取所选文件名")
            return cursor.getString(0)
        }
    }

    fun withFileBuffer(file: File, maximumBytes: Long, action: (ByteBuffer) -> Unit) {
        val length = file.length()
        if (length <= 0L) throw IOException("文件为空")
        if (length > maximumBytes) throw IOException("文件超过长度限制")
        file.inputStream().channel.use { channel ->
            action(channel.map(FileChannel.MapMode.READ_ONLY, 0, channel.size()))
        }
    }

    fun copyUriToTempFile(activity: Activity, uri: Uri, maximumBytes: Long, prefix: String): File {
        val temporary = File.createTempFile(prefix, ".tmp", activity.cacheDir)
        try {
            val input = activity.contentResolver.openInputStream(uri) ?: throw IOException("无法打开所选文件")
            input.use { stream ->
                temporary.outputStream().use { output ->
                    val chunk = ByteArray(65536)
                    var total = 0L
                    while (true) {
                        val count = stream.read(chunk)
                        if (count < 0) break
                        total += count
                        if (total > maximumBytes) throw IOException("文件超过长度限制")
                        output.write(chunk, 0, count)
                    }
                    if (total == 0L) throw IOException("文件为空")
                }
            }
            return temporary
        } catch (error: IOException) {
            temporary.delete()
            throw error
        } catch (error: SecurityException) {
            temporary.delete()
            throw error
        }
    }

    fun withUriBuffer(activity: Activity, uri: Uri, maximumBytes: Long, prefix: String, action: (ByteBuffer) -> Unit) {
        val temporary = File.createTempFile(prefix, ".tmp", activity.cacheDir)
        try {
            val input = activity.contentResolver.openInputStream(uri) ?: throw IOException("无法打开所选文件")
            input.use { stream ->
                temporary.outputStream().use { output ->
                    val chunk = ByteArray(DEFAULT_BUFFER_SIZE)
                    var total = 0L
                    while (true) {
                        val count = stream.read(chunk)
                        if (count < 0) break
                        total += count
                        if (total > maximumBytes) throw IOException("文件超过长度限制")
                        output.write(chunk, 0, count)
                    }
                    if (total == 0L) throw IOException("文件为空")
                }
            }
            temporary.inputStream().channel.use { channel ->
                action(channel.map(FileChannel.MapMode.READ_ONLY, 0, channel.size()))
            }
        } finally {
            temporary.delete()
        }
    }

    fun queryPlayerPosition(worker: Executor, onSuccess: (PlayerBlockPos) -> Unit, onError: (String) -> Unit) {
        worker.execute {
            try {
                val data = FeatureRegistry.query("building", "playerPosition")
                val pos = PlayerBlockPos(data.getInt("x"), data.getInt("y"), data.getInt("z"))
                main.post { onSuccess(pos) }
            } catch (error: NativeFailure) {
                main.post { onError(error.message ?: "当前无法读取玩家坐标") }
            }
        }
    }

    private fun emptyNotice(context: Context, text: String): TextView {
        val d = KraftKit.dp(context, 1)
        return TextView(context).apply {
            this.text = text
            textSize = 12f
            setTextColor(KraftKit.inkSecondary(context))
            background = KraftKit.noteCard(context)
            setPadding(d * 12, d * 12, d * 12, d * 12)
            setLineSpacing(d * 3f, 1f)
        }
    }

    private fun fileRow(context: Context, file: File, onClick: () -> Unit): LinearLayout {
        val d = KraftKit.dp(context, 1)
        return LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            background = KraftKit.secondaryButton(context)
            setPadding(d * 12, d * 9, d * 12, d * 9)
            KraftKit.bindPressFeedback(this)
            setOnClickListener { onClick() }
            addView(LinearLayout(context).apply {
                orientation = LinearLayout.VERTICAL
                addView(TextView(context).apply {
                    text = file.name
                    textSize = 13f
                    typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                    setTextColor(KraftKit.ink(context))
                    maxLines = 1
                    ellipsize = TextUtils.TruncateAt.MIDDLE
                })
                addView(TextView(context).apply {
                    val ext = file.extension.uppercase(Locale.ROOT).ifEmpty { "FILE" }
                    text = "$ext · ${formatSize(file.length())}"
                    textSize = 10.5f
                    setTextColor(KraftKit.inkMuted(context))
                    setPadding(0, d * 2, 0, 0)
                })
            }, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
            addView(TextView(context).apply {
                text = "选择"
                textSize = 11f
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                setTextColor(KraftKit.vermilion(context))
                background = KraftKit.openStamp(context)
                setPadding(d * 8, d * 3, d * 8, d * 3)
            }, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { marginStart = d * 8 })
        }
    }
}
