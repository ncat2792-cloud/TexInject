package com.vdl.kong520.ui

import android.app.Activity
import android.app.Dialog
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ColorSpace
import android.graphics.ImageDecoder
import android.graphics.Paint
import android.graphics.Rect
import android.text.Editable
import android.text.InputType
import android.text.TextWatcher
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.CheckBox
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.nativeData
import com.vdl.kong520.feature.FeatureRegistry
import com.vdl.kong520.settings.SettingsStore
import org.json.JSONObject
import java.io.IOException
import java.nio.ByteBuffer
import java.util.concurrent.Executor
import kotlin.math.roundToInt

/** Two-pane Pixel Art Import panel reading PNG/JPG from `files/netease/` and exporting/importing `.IBuild`. */
internal class PixelArtPanel(
    private val activity: Activity,
    private val worker: Executor,
    private val openProjection: () -> Unit,
    private val message: (String) -> Unit
) {
    private val ui: Context = KraftScale.context(activity)
    private data class Material(val argb: Int, val name: String, val data: Int, val count: Int)
    private data class Preview(val sourceName: String, val bitmap: Bitmap, val materials: List<Material>, val indices: ByteBuffer)

    fun open(): Dialog {
        val d = KraftKit.dp(ui, 1)
        val store = SettingsStore.open(activity)
        val rotateAngles = listOf(0, 90, 180, 270)
        val rotateLabels = listOf("0°", "90°", "180°", "270°")
        var targetWidth = store.pixelArtWidth
        var rotateX = store.pixelArtRotateX
        var rotateY = store.pixelArtRotateY
        var autoMaps = store.pixelArtAutoMaps
        var currentPreview: Preview? = null
        var lastSourceName: String? = null
        var lastSourceProvider: (() -> ImageDecoder.Source)? = null
        var busy = false
        var picker: Dialog? = null
        val actionButtons = mutableListOf<TextView>()

        val sourceInfo = TextView(ui).apply {
            text = "从 files/netease/ 选择 PNG / JPG / JPEG 图片转换为方块画。"
            textSize = 12f
            setTextColor(KraftKit.inkSecondary(ui))
            setLineSpacing(d * 2f, 1f)
        }
        val widthInput = BuildPanelKit.inputField(ui, "目标宽度（1–512，默认 64）", targetWidth.toString()).apply {
            inputType = InputType.TYPE_CLASS_NUMBER
        }
        val speedInput = BuildPanelKit.inputField(ui, "1..200000 方块/秒", store.pixelArtBlocksPerSecond.toString(), numeric = true, signed = false)
        val outputName = BuildPanelKit.inputField(ui, "导出文件名（默认 pixel_art）", "pixel_art")
        val pathHint = TextView(ui).apply {
            textSize = 11f
            setTextColor(KraftKit.inkMuted(ui))
            setPadding(0, d * 5, 0, 0)
        }
        val previewStatus = TextView(ui).apply {
            text = "尚未生成方块预览"
            textSize = 12f
            setTextColor(KraftKit.ink(ui))
            setPadding(0, 0, 0, d * 6)
        }
        val previewHost = LinearLayout(ui).apply { orientation = LinearLayout.VERTICAL }

        lateinit var workspace: BuildPanelKit.Workspace
        lateinit var redrawBtn: TextView
        lateinit var exportBtn: TextView
        lateinit var projectBtn: TextView
        lateinit var directBuildBtn: TextView

        fun readTargetWidth(): Int? {
            val parsed = widthInput.text.toString().trim().toIntOrNull()
            if (parsed == null || parsed !in 1..MAX_WIDTH) {
                message("目标宽度需在 1–$MAX_WIDTH 之间")
                return null
            }
            targetWidth = parsed
            store.setPixelArtWidth(parsed)
            return parsed
        }

        fun updatePathHint() {
            val base = outputName.text.toString().trim().ifEmpty { "pixel_art" }
            val dirText = try {
                NeteaseFileDirectory.resolve(ui).absolutePath
            } catch (_: IOException) {
                "files/netease"
            }
            val fileName = if (base.endsWith(".IBuild", ignoreCase = true)) base else "$base.IBuild"
            pathHint.text = "输出目录：$dirText/$fileName"
        }

        fun syncButtons() {
            val hasBlocks = currentPreview != null && currentPreview!!.materials.isNotEmpty()
            val hasSource = lastSourceProvider != null
            actionButtons.forEach { it.isEnabled = !busy; it.alpha = if (!busy) 1f else 0.5f }
            redrawBtn.isEnabled = !busy && hasSource
            redrawBtn.alpha = if (redrawBtn.isEnabled) 1f else 0.5f
            listOf(exportBtn, projectBtn, directBuildBtn).forEach { btn ->
                btn.isEnabled = !busy && hasBlocks
                btn.alpha = if (btn.isEnabled) 1f else 0.5f
            }
        }

        fun renderPreview(preview: Preview) {
            currentPreview = preview
            val totalBlocks = preview.materials.sumOf { it.count }
            workspace.badge.text = "${preview.bitmap.width}×${preview.bitmap.height}"
            sourceInfo.text = "当前图片：${preview.sourceName}\n尺寸：${preview.bitmap.width} × ${preview.bitmap.height} · $totalBlocks 个方块 · 旋转 X:${rotateX}° Y:${rotateY}°"
            previewStatus.text = "${preview.bitmap.width} × ${preview.bitmap.height} · $totalBlocks 个方块 · ${preview.materials.size} 种材料"
            previewHost.removeAllViews()
            previewHost.addView(PixelPreview(ui, preview.bitmap, d * 8, d * 240))
            if (preview.materials.isEmpty()) {
                previewHost.addView(TextView(ui).apply {
                    text = "图片全透明，没有可转换的方块。"
                    textSize = 12f
                    setTextColor(KraftKit.inkMuted(ui))
                    setPadding(0, d * 8, 0, 0)
                })
                syncButtons()
                return
            }
            for (material in preview.materials.sortedByDescending { it.count }) {
                previewHost.addView(LinearLayout(ui).apply {
                    orientation = LinearLayout.HORIZONTAL
                    gravity = Gravity.CENTER_VERTICAL
                    setPadding(0, d * 4, 0, d * 4)
                    addView(View(ui).apply { setBackgroundColor(material.argb) },
                        LinearLayout.LayoutParams(d * 14, d * 14).apply { marginEnd = d * 8 })
                    addView(TextView(ui).apply {
                        val name = material.name.removePrefix("minecraft:")
                        text = "$name [${material.data}]  × ${material.count}"
                        textSize = 11.5f
                        setTextColor(KraftKit.ink(ui))
                    })
                })
            }
            syncButtons()
        }

        fun runConvert(label: String, decode: () -> ImageDecoder.Source, resetOutputName: Boolean) {
            val width = readTargetWidth() ?: return
            if (busy) return
            lastSourceName = label
            lastSourceProvider = decode
            busy = true
            previewStatus.text = "正在按宽度 $width 转换 $label …"
            syncButtons()
            worker.execute {
                val result = try {
                    Result.success(convert(label, decode(), width))
                } catch (error: IOException) {
                    Result.failure(error)
                } catch (error: SecurityException) {
                    Result.failure(error)
                } catch (error: NativeFailure) {
                    Result.failure(error)
                }
                activity.runOnUiThread {
                    busy = false
                    if (!workspace.dialog.isShowing) return@runOnUiThread
                    result.onSuccess { preview ->
                        if (resetOutputName) outputName.setText(label.substringBeforeLast('.').ifBlank { "pixel_art" })
                        renderPreview(preview)
                    }.onFailure {
                        previewStatus.text = it.message ?: "转换图片失败"
                        message(it.message ?: "转换图片失败")
                        syncButtons()
                    }
                }
            }
        }

        fun loadIntoBuilding(openTarget: (() -> Unit)?, startImmediately: Boolean) {
            val preview = currentPreview ?: return
            if (busy) return
            val rate = if (startImmediately) {
                val parsed = speedInput.text.toString().trim().toIntOrNull()
                if (parsed == null || parsed !in MIN_SPEED..MAX_SPEED) {
                    KraftToast.rejectInput(activity, speedInput, "请输入 $MIN_SPEED..$MAX_SPEED")
                    return
                }
                store.setPixelArtBlocksPerSecond(parsed)
                parsed
            } else {
                store.pixelArtBlocksPerSecond
            }
            busy = true
            val displayName = outputName.text.toString().trim().ifEmpty { preview.sourceName }
            previewStatus.text = if (startImmediately) "正在载入并启动像素画施工…" else "正在载入建筑模块…"
            syncButtons()
            worker.execute {
                val res = try {
                    val bytes = exportIBuildBuffer(preview, rotateX, rotateY)
                    val loaded = nativeData(Native.actionBinary("building", "load",
                        JSONObject().put("format", "ibuild").put("name", displayName).toString(), bytes, arrayOfNulls<ByteBuffer>(1)))
                    FeatureRegistry.action("building", "configure", JSONObject().put("rotateX", 0).put("rotateY", 0))
                    ProjectionTextures.sync(activity)
                    if (startImmediately) {
                        val revision = loaded.getString("revision")
                        FeatureRegistry.action("building", "build", JSONObject()
                            .put("revision", revision)
                            .put("anchor", "player")
                            .put("blocksPerSecond", rate)
                            .put("autoMaps", autoMaps))
                    }
                    Result.success(loaded)
                } catch (error: NativeFailure) {
                    Result.failure(error)
                }
                activity.runOnUiThread {
                    busy = false
                    if (!workspace.dialog.isShowing) return@runOnUiThread
                    syncButtons()
                    res.onSuccess { loaded ->
                        val count = loaded.getString("totalBlocks")
                        if (startImmediately) {
                            BuildImportProgressOverlay.show(activity, worker, displayName, pixelArt = true)
                            message("已开始施工 $count 个像素画方块")
                            workspace.dialog.dismiss()
                        } else {
                            message("已载入 $count 个像素画方块")
                            workspace.dialog.dismiss()
                            openTarget?.invoke()
                        }
                    }.onFailure {
                        previewStatus.text = it.message ?: "载入建筑失败"
                        message(it.message ?: "载入建筑失败")
                    }
                }
            }
        }

        workspace = BuildPanelKit.createWorkspace(
            activity = activity,
            eyebrow = "建筑工具 · 固定目录 files/netease/",
            title = "像素画导入",
            subtitle = "从 files/netease/ 选择图片，按目标宽度与 X/Y 旋转导出 IBuild 或直接施工/投影",
            seed = 461L,
            onShow = { updatePathHint(); syncButtons() },
            onDismiss = { picker?.dismiss() }
        )

        val sourceCard = BuildPanelKit.sectionCard(ui, "01", "图片来源与宽度").apply {
            addView(sourceInfo)
            val chooseBtn = BuildPanelKit.compactButton(ui, "选择 files/netease/ 图片", primary = false) {
                picker?.dismiss()
                picker = NeteaseFileDirectory.showPicker(
                    activity = activity,
                    title = "选择像素画图片",
                    subtitle = "来自 files/netease/ · PNG / JPG / JPEG",
                    extensions = IMAGE_EXTENSIONS,
                    fallbackMime = "image/*",
                    onFile = { file -> runConvert(file.name, { ImageDecoder.createSource(file) }, resetOutputName = true) },
                    onUri = { uri ->
                        val name = try { NeteaseFileDirectory.displayName(activity, uri) } catch (_: IOException) { "pixel_art.png" }
                        runConvert(name, { ImageDecoder.createSource(ui.contentResolver, uri) }, resetOutputName = true)
                    }
                )
            }
            actionButtons += chooseBtn
            BuildPanelKit.addSpacer(this, chooseBtn, 6)
            addView(TextView(ui).apply {
                text = "目标宽度（1–512，按原图宽高比自动计算高度）"
                textSize = 11f
                setTextColor(KraftKit.inkMuted(ui))
                setPadding(0, d * 8, 0, d * 3)
            })
            val widthRow = LinearLayout(ui).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
            }
            widthRow.addView(widthInput, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
            redrawBtn = BuildPanelKit.compactButton(ui, "应用重绘", primary = false) {
                val label = lastSourceName ?: return@compactButton
                val provider = lastSourceProvider ?: return@compactButton
                runConvert(label, provider, resetOutputName = false)
            }
            widthRow.addView(redrawBtn, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { marginStart = d * 6 })
            addView(widthRow, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        }
        workspace.leftColumn.addView(sourceCard)

        val transformCard = BuildPanelKit.sectionCard(ui, "02", "旋转与输出").apply {
            addView(TextView(ui).apply {
                text = "X 轴旋转"
                textSize = 11f
                setTextColor(KraftKit.inkMuted(ui))
                setPadding(0, 0, 0, d * 4)
            })
            val (rotXBar, _) = BuildPanelKit.choiceBar(ui, rotateLabels, rotateAngles.indexOf(rotateX).coerceAtLeast(0)) { idx ->
                rotateX = rotateAngles[idx]
                store.setPixelArtRotation(rotateX, rotateY)
                currentPreview?.let(::renderPreview)
            }
            addView(rotXBar)
            addView(TextView(ui).apply {
                text = "Y 轴旋转"
                textSize = 11f
                setTextColor(KraftKit.inkMuted(ui))
                setPadding(0, d * 6, 0, d * 4)
            })
            val (rotYBar, _) = BuildPanelKit.choiceBar(ui, rotateLabels, rotateAngles.indexOf(rotateY).coerceAtLeast(0)) { idx ->
                rotateY = rotateAngles[idx]
                store.setPixelArtRotation(rotateX, rotateY)
                currentPreview?.let(::renderPreview)
            }
            addView(rotYBar)
            addView(TextView(ui).apply {
                text = "导入速度（$MIN_SPEED–$MAX_SPEED 方块/秒）"
                textSize = 11f
                setTextColor(KraftKit.inkMuted(ui))
                setPadding(0, d * 8, 0, d * 3)
            })
            addView(speedInput)
            val autoMapBox = CheckBox(ui).apply {
                text = "导入完成后自动构建地图并存箱"
                textSize = 11.5f
                isChecked = autoMaps
                setTextColor(KraftKit.ink(ui))
                KraftKit.styleCheckBox(this)
                setOnCheckedChangeListener { _, checked ->
                    autoMaps = checked
                    store.setPixelArtAutoMaps(checked)
                }
            }
            BuildPanelKit.addSpacer(this, autoMapBox, 6)
            addView(TextView(ui).apply {
                text = "自动对齐至 128×128 地图网格；施工完成后逐格创建地图并存放到画作外侧箱子（每 27 张自动增设新箱子）。"
                textSize = 10.5f
                setTextColor(KraftKit.inkMuted(ui))
                setPadding(d * 4, 0, d * 4, d * 2)
            })
            BuildPanelKit.addSpacer(this, outputName, 6)
            addView(pathHint)
        }
        BuildPanelKit.addSpacer(workspace.leftColumn, transformCard, 8)
        outputName.addTextChangedListener(object : TextWatcher {
            override fun afterTextChanged(s: Editable?) = updatePathHint()
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) = Unit
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) = Unit
        })

        val previewCard = BuildPanelKit.sectionCard(ui, "预览", "方块效果与材料清单", recessed = true).apply {
            addView(previewStatus)
            addView(previewHost)
        }
        workspace.rightColumn.addView(previewCard)

        exportBtn = BuildPanelKit.footerButton(ui, "保存 IBuild", primary = false) {
            val preview = currentPreview ?: return@footerButton
            val base = outputName.text.toString().trim().ifEmpty { "pixel_art" }
            if (busy) return@footerButton
            busy = true
            syncButtons()
            worker.execute {
                val res = try {
                    val bytes = exportIBuildBuffer(preview, rotateX, rotateY)
                    Result.success(NeteaseFileDirectory.writeOutput(ui, base, "IBuild", bytes))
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
                    syncButtons()
                    res.onSuccess { file ->
                        previewStatus.text = "已导出：${file.absolutePath}"
                        message("像素画已保存至 ${file.name}")
                    }.onFailure {
                        message(it.message ?: "导出失败")
                    }
                }
            }
        }
        projectBtn = BuildPanelKit.footerButton(ui, "载入投影", primary = false) { loadIntoBuilding(openProjection, startImmediately = false) }
        directBuildBtn = BuildPanelKit.footerButton(ui, "开始导入", primary = true) { loadIntoBuilding(null, startImmediately = true) }
        listOf(exportBtn, projectBtn, directBuildBtn).forEachIndexed { idx, btn ->
            workspace.footer.addView(btn, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply {
                if (idx > 0) marginStart = d * 6
            })
        }
        return workspace.dialog
    }

    private fun exportIBuildBuffer(preview: Preview, rotateX: Int, rotateY: Int): ByteBuffer {
        val request = JSONObject()
            .put("width", preview.bitmap.width)
            .put("height", preview.bitmap.height)
            .put("rotateX", rotateX)
            .put("rotateY", rotateY)
            .toString()
        val output = arrayOfNulls<ByteBuffer>(1)
        val indices = preview.indices.duplicate()
        indices.clear()
        nativeData(Native.actionBinary("building", "pixelArtExport", request, indices, output))
        return checkNotNull(output[0])
    }

    private fun convert(sourceName: String, source: ImageDecoder.Source, requestedWidth: Int): Preview {
        val limits = nativeData(Native.query("building", "pixelArtLimits"))
        val maximumSide = limits.getInt("maximumSide")
        val argbBytes = limits.getInt("argbBytes")
        val clampedWidth = requestedWidth.coerceIn(1, maximumSide)
        val image = ImageDecoder.decodeBitmap(source) { decoder, info, _ ->
            val origW = info.size.width.coerceAtLeast(1)
            val origH = info.size.height.coerceAtLeast(1)
            var scaledW = clampedWidth
            var scaledH = (origH.toDouble() * scaledW / origW).roundToInt().coerceAtLeast(1)
            if (scaledH > maximumSide) {
                scaledH = maximumSide
                scaledW = (origW.toDouble() * scaledH / origH).roundToInt().coerceIn(1, maximumSide)
            }
            decoder.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
            decoder.setTargetColorSpace(ColorSpace.get(ColorSpace.Named.SRGB))
            decoder.setTargetSize(scaledW, scaledH)
        }
        val width = image.width
        val height = image.height
        val pixels = IntArray(width * height)
        try {
            image.getPixels(pixels, 0, width, 0, 0, width, height)
        } finally {
            image.recycle()
        }
        val argb = ByteBuffer.allocateDirect(pixels.size * argbBytes)
        argb.asIntBuffer().put(pixels)
        val request = JSONObject().put("width", width).put("height", height)
        val result = arrayOfNulls<ByteBuffer>(1)
        val response = nativeData(Native.actionBinary("building", "pixelArtPreview", request.toString(), argb, result))
        val indices = checkNotNull(result[0])

        val colors = IntArray(INDEX_VALUES)
        val rows = response.getJSONArray("materials")
        val materials = List(rows.length()) { position ->
            val row = rows.getJSONObject(position)
            val color = row.getLong("argb").toInt()
            colors[row.getInt("index")] = color
            Material(color, row.getString("name"), row.getInt("data"), row.getInt("count"))
        }
        for (index in pixels.indices) pixels[index] = colors[indices.get(index).toUByte().toInt()]
        return Preview(sourceName, Bitmap.createBitmap(pixels, width, height, Bitmap.Config.ARGB_8888), materials, indices)
    }

    private class PixelPreview(
        context: Context, private val bitmap: Bitmap, private val tile: Int, private val maxHeight: Int
    ) : View(context) {
        private val paint = Paint().apply { isFilterBitmap = false; isAntiAlias = false }
        private val bounds = Rect()

        override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
            val width = MeasureSpec.getSize(widthMeasureSpec)
            val height = (width.toLong() * bitmap.height / bitmap.width).toInt()
            setMeasuredDimension(width, height.coerceIn(1, maxHeight))
        }

        override fun onDraw(canvas: Canvas) {
            val scale = minOf(width.toFloat() / bitmap.width, height.toFloat() / bitmap.height)
            val drawnWidth = (bitmap.width * scale).toInt().coerceAtLeast(1)
            val drawnHeight = (bitmap.height * scale).toInt().coerceAtLeast(1)
            val left = (width - drawnWidth) / 2
            val top = (height - drawnHeight) / 2
            bounds.set(left, top, left + drawnWidth, top + drawnHeight)
            canvas.save()
            canvas.clipRect(bounds)
            canvas.drawColor(Color.WHITE)
            paint.color = Color.LTGRAY
            for (y in 0 until drawnHeight step tile) {
                val offset = if ((y / tile) % 2 == 0) 0 else tile
                for (x in offset until drawnWidth step tile * 2) {
                    canvas.drawRect((left + x).toFloat(), (top + y).toFloat(),
                        (left + x + tile).toFloat(), (top + y + tile).toFloat(), paint)
                }
            }
            canvas.drawBitmap(bitmap, null, bounds, paint)
            canvas.restore()
        }
    }

    private companion object {
        const val INDEX_VALUES = 256
        const val MAX_WIDTH = 512
        const val MIN_SPEED = 1
        const val MAX_SPEED = 200000
        val IMAGE_EXTENSIONS = setOf("png", "jpg", "jpeg")
    }
}
