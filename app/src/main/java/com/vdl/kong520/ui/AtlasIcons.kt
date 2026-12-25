package com.vdl.kong520.ui

import android.app.Activity
import android.app.Dialog
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Rect
import android.net.Uri
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.widget.GridLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.app.ModuleAssets
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.util.concurrent.Executor
import kotlin.math.min
import kotlin.math.roundToInt

internal class AtlasIcons(private val activity: Activity, private val worker: Executor) {
    private val ui: Context = KraftScale.context(activity)
    private val tiles = linkedMapOf<String, Bitmap>()
    private val titles = mutableMapOf<String, String>()
    private val sheet by lazy { ModuleAssets.bitmap(ui, "data/atlas-markers.png", SIDE * COLUMNS, SIDE * COLUMNS) }
    private var chooser: Dialog? = null
    private var editor: Dialog? = null

    private fun dp(value: Int) = (value * ui.resources.displayMetrics.density).roundToInt()

    fun load(library: JSONObject) {
        val kinds = library.getJSONArray("builtins")
        val labels = listOf(
            "旗帜", "住处", "营火", "矿点", "危险", "地标", "城堡", "瞭望塔", "风车",
            "工坊", "仓库", "市政厅", "农场", "温室", "马厩", "畜棚", "刷怪塔", "交易所",
            "桥梁", "码头", "灯塔", "下界传送门", "下界枢纽", "矿车站", "出生点", "商店", "邮局",
            "图书馆", "旅馆", "活动大厅", "附魔室", "酿造室", "竞技场", "树屋", "蘑菇屋", "海底基地"
        )
        for (i in 0 until kinds.length()) {
            val key = kinds.getString(i)
            titles[key] = labels[i]
            tiles[key] = Bitmap.createBitmap(sheet, i % COLUMNS * SIDE, i / COLUMNS * SIDE, SIDE, SIDE)
        }
        val custom = library.getJSONArray("custom")
        for (i in 0 until custom.length()) {
            val pixels = custom.getJSONArray(i)
            put("custom-${i + 1}", IntArray(COUNT) { pixels.getInt(it) })
        }
    }

    fun put(key: String, pixels: IntArray) {
        tiles[key] = Bitmap.createBitmap(pixels, SIDE, SIDE, Bitmap.Config.ARGB_8888)
    }

    fun image(key: String): Bitmap? = tiles[key]

    fun close() {
        editor?.dismiss()
        chooser?.dismiss()
    }

    fun choose(save: (IntArray, (String) -> Unit) -> Unit, select: (String) -> Unit) {
        val grid = GridLayout(ui).apply { columnCount = 5 }
        for ((key, tile) in tiles) {
            grid.addView(ImageView(ui).apply {
                contentDescription = titles[key] ?: "自绘图标 ${key.removePrefix("custom-")}"
                setImageBitmap(tile)
                setPadding(dp(6), dp(6), dp(6), dp(6))
                setOnClickListener { select(key); chooser!!.dismiss() }
            }, dp(48), dp(48))
        }
        chooser = KraftDialog.build(
            context = ui,
            title = "标记图徽",
            body = KraftKit.scrollView(ui).apply { addView(grid) },
            actions = listOf(
                KraftDialog.Action("返回", primary = false),
                KraftDialog.Action("绘制或导入图标", primary = true) { _, _ -> draw(save, select) }
            )
        ).also { it.show() }
    }

    private fun draw(save: (IntArray, (String) -> Unit) -> Unit, select: (String) -> Unit) {
        val board = PixelBoard(ui)
        val content = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            addView(board, dp(224), dp(224))
        }
        val palette = GridLayout(ui).apply { columnCount = 6 }
        val swatches = intArrayOf(0x3b2d28, 0x86552c, 0xc95e34, 0xe8af41, 0x859243, 0x237157,
            0x2c7ba2, 0x4f486d, 0xab4668, 0xd8ba96, 0xffffff)
        for (swatch in swatches) {
            palette.addView(View(ui).apply {
                val color = swatch or Color.BLACK
                setBackgroundColor(color)
                setOnClickListener { board.color = color }
            }, dp(36), dp(36))
        }
        palette.addView(TextView(ui).apply {
            text = "擦除"
            gravity = Gravity.CENTER
            textSize = 12f
            setOnClickListener { board.color = Color.TRANSPARENT }
        }, dp(40), dp(36))
        content.addView(palette)
        val dialog = KraftDialog.build(
            context = ui,
            title = "16 × 16 图徽",
            body = KraftKit.scrollView(ui).apply { addView(content) },
            actions = listOf(
                KraftDialog.Action("取消", primary = false),
                KraftDialog.Action("导入图片", primary = false, autoDismiss = false) { modal, _ -> pick(board, modal) },
                KraftDialog.Action("保存", primary = true, autoDismiss = false) { modal, _ ->
                    val pixels = board.pixels.copyOf()
                    save(pixels) { key ->
                        if (modal.isShowing) {
                            put(key, pixels)
                            select(key)
                            modal.dismiss()
                        }
                    }
                }
            )
        )
        editor = dialog
        dialog.show()
    }

    private fun pick(board: PixelBoard, dialog: Dialog) {
        PackLibraryDocumentPicker.show(activity, "image/*") { result ->
            result.onFailure { KraftToast.show(activity, requireNotNull(it.message)) }
            val uri = result.getOrNull() ?: return@show
            worker.execute {
                try {
                    val pixels = readImage(ui, uri)
                    activity.runOnUiThread {
                        if (dialog.isShowing) {
                            pixels.copyInto(board.pixels)
                            board.invalidate()
                        }
                    }
                } catch (error: IOException) {
                    activity.runOnUiThread {
                        if (dialog.isShowing) KraftToast.show(activity, requireNotNull(error.message))
                    }
                }
            }
        }
    }

    private class PixelBoard(context: Context) : View(context) {
        val pixels = IntArray(COUNT)
        var color = 0xff3b2d28.toInt()
        private val paint = Paint()

        override fun onDraw(canvas: Canvas) {
            val unit = width.toFloat() / SIDE
            for (i in pixels.indices) {
                val left = i % SIDE * unit
                val top = i / SIDE * unit
                paint.color = if ((i % SIDE + i / SIDE) % 2 == 0) 0xffdedbd4.toInt() else 0xfff8f6f2.toInt()
                canvas.drawRect(left, top, left + unit, top + unit, paint)
                paint.color = pixels[i]
                canvas.drawRect(left, top, left + unit, top + unit, paint)
            }
        }

        override fun onTouchEvent(event: MotionEvent): Boolean {
            if (event.actionMasked == MotionEvent.ACTION_DOWN) parent.requestDisallowInterceptTouchEvent(true)
            if (event.actionMasked == MotionEvent.ACTION_MOVE || event.actionMasked == MotionEvent.ACTION_DOWN) {
                for (i in 0 until event.historySize) stamp(event.getHistoricalX(i), event.getHistoricalY(i))
                stamp(event.x, event.y)
                invalidate()
            }
            return true
        }

        private fun stamp(x: Float, y: Float) {
            if (x < 0 || y < 0 || x >= width || y >= height) return
            pixels[(y * SIDE / height).toInt() * SIDE + (x * SIDE / width).toInt()] = color
        }
    }

    companion object {
        private const val COLUMNS = 6
        const val SIDE = 16
        const val COUNT = SIDE * SIDE
        private const val BYTE_LIMIT = 8 * 1024 * 1024
        private const val EDGE_LIMIT = 4096

        private fun readImage(context: Context, uri: Uri): IntArray {
            val input = context.contentResolver.openInputStream(uri) ?: throw IOException("无法打开图标")
            val bytes = ByteArrayOutputStream()
            input.use {
                val buffer = ByteArray(DEFAULT_BUFFER_SIZE)
                while (true) {
                    val n = it.read(buffer)
                    if (n < 0) break
                    if (n == 0 || bytes.size() + n > BYTE_LIMIT) throw IOException("图片无法读取或超过 8 MiB")
                    bytes.write(buffer, 0, n)
                }
            }
            return decode(bytes.toByteArray())
        }

        fun decode(data: ByteArray): IntArray {
            val info = BitmapFactory.Options().apply { inJustDecodeBounds = true }
            BitmapFactory.decodeByteArray(data, 0, data.size, info)
            if (info.outMimeType != "image/png" && info.outMimeType != "image/jpeg")
                throw IOException("请选择 PNG 或 JPEG 图片")
            if (info.outWidth !in 1..EDGE_LIMIT || info.outHeight !in 1..EDGE_LIMIT)
                throw IOException("图片每边最多 4096 像素")
            val options = BitmapFactory.Options().apply { inSampleSize = 1 }
            while (maxOf(info.outWidth, info.outHeight) / options.inSampleSize > 64) options.inSampleSize *= 2
            val image = BitmapFactory.decodeByteArray(data, 0, data.size, options) ?: throw IOException("图片解码失败")
            val output = Bitmap.createBitmap(SIDE, SIDE, Bitmap.Config.ARGB_8888)
            val scale = min(SIDE.toFloat() / image.width, SIDE.toFloat() / image.height)
            val w = maxOf(1, (image.width * scale).roundToInt())
            val h = maxOf(1, (image.height * scale).roundToInt())
            val x = (SIDE - w) / 2
            val y = (SIDE - h) / 2
            Canvas(output).drawBitmap(image, null, Rect(x, y, x + w, y + h), Paint(Paint.FILTER_BITMAP_FLAG))
            return IntArray(COUNT).apply { output.getPixels(this, 0, SIDE, 0, 0, SIDE, SIDE) }
        }
    }
}
