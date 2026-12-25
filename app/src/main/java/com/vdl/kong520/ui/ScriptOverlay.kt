package com.vdl.kong520.ui

import android.app.Activity
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.os.Handler
import android.os.Looper
import android.text.TextPaint
import android.text.TextUtils
import android.util.TypedValue
import android.view.View
import android.widget.FrameLayout
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.nativeData
import org.json.JSONArray
import org.json.JSONObject
import java.util.concurrent.Executors

internal class ScriptOverlay(
    activity: Activity,
    private val readScreen: (String) -> JSONObject = { version -> nativeData(Native.query("scripts", "screen/" + version)) }
) : View(activity) {
    companion object {
        @Volatile private var current: ScriptOverlay? = null

        fun activate(): Boolean {
            val overlay = current ?: return false
            return overlay.main.post { overlay.requestFrame() }
        }
    }

    private data class Label(val x: Float, val y: Float, val size: Float, val color: Int, val text: String)
    private data class Primitive(val points: FloatArray, val width: Float, val color: Int)
    private data class Frame(val version: String, val labels: List<Label>, val drawing: List<Primitive>) {
        val visible = labels.isNotEmpty() || drawing.isNotEmpty()
    }

    private val decor = activity.window.decorView as FrameLayout
    private val main = Handler(Looper.getMainLooper())
    private val reader = Executors.newSingleThreadExecutor()
    private val text = TextPaint(Paint.ANTI_ALIAS_FLAG).apply { textAlign = Paint.Align.CENTER }
    private val brush = Paint(Paint.ANTI_ALIAS_FLAG)
    private val triangle = Path()
    private var frame = Frame("", emptyList(), emptyList())
    private var resumed = false
    private var pending = false
    private var reading = false
    private val poll = Runnable { requestFrame() }

    init {
        visibility = GONE
        importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_NO
        decor.addView(this, FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT)
        current = this
    }

    fun pause() {
        resumed = false
        pending = pending || reading || frame.visible
        frame = Frame("", emptyList(), emptyList())
        removeCallbacks(poll)
        visibility = GONE
    }

    fun resume() {
        resumed = true
        if (pending) requestFrame()
    }

    fun close() {
        current = null
        pause()
        decor.removeView(this)
        reader.shutdown()
    }

    private fun requestFrame() {
        if (!resumed || reading) {
            pending = true
            return
        }
        removeCallbacks(poll)
        pending = false
        reading = true
        val previous = frame
        reader.execute {
            val response = readScreen(previous.version)
            val next = if (response.getString("version") == previous.version) previous else decode(response)
            main.post { display(previous, next) }
        }
    }

    private fun display(previous: Frame, next: Frame) {
        reading = false
        // A pause invalidates a read even when the activity resumes before it finishes.
        if (previous !== frame) {
            if (resumed) requestFrame()
            return
        }
        if (next !== frame) {
            frame = next
            invalidate()
        }
        visibility = if (frame.visible) VISIBLE else GONE
        if (pending || frame.visible) postOnAnimation(poll)
    }

    private fun decode(data: JSONObject): Frame {
        val labels = ArrayList<Label>()
        val drawing = ArrayList<Primitive>()
        data.getJSONArray("labels").forEachRow { row ->
            labels.add(Label(row.getDouble("x").toFloat(), row.getDouble("y").toFloat(),
                row.getDouble("size").toFloat(), row.getLong("color").toInt(), row.getString("text")))
        }
        data.getJSONArray("drawing").forEachRow { row ->
            val points = row.getJSONArray("points")
            val coords = FloatArray(points.length()) { points.getDouble(it).toFloat() }
            drawing.add(Primitive(coords, row.getDouble("width").toFloat(), row.getLong("color").toInt()))
        }
        return Frame(data.getString("version"), labels, drawing)
    }

    private fun JSONArray.forEachRow(action: (JSONObject) -> Unit) {
        for (owner in 0 until length()) {
            val rows = getJSONArray(owner)
            for (index in 0 until rows.length()) action(rows.getJSONObject(index))
        }
    }

    override fun onDraw(canvas: Canvas) {
        for (shape in frame.drawing) drawShape(canvas, shape)
        for (label in frame.labels) drawLabel(canvas, label)
    }

    private fun drawShape(canvas: Canvas, shape: Primitive) {
        brush.color = shape.color
        val p = shape.points
        if (p.size == 4) {
            brush.strokeWidth = shape.width
            canvas.drawLine(p[0] * width, p[1] * height, p[2] * width, p[3] * height, brush)
            return
        }
        triangle.rewind()
        triangle.moveTo(p[0] * width, p[1] * height)
        triangle.lineTo(p[2] * width, p[3] * height)
        triangle.lineTo(p[4] * width, p[5] * height)
        triangle.close()
        canvas.drawPath(triangle, brush)
    }

    private fun drawLabel(canvas: Canvas, label: Label) {
        val metrics = resources.displayMetrics
        val margin = 5f * metrics.density
        val available = width - 2 * margin
        if (available <= 0 || height <= 2 * margin) return
        text.textSize = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, label.size, metrics)
        text.color = label.color
        text.setShadowLayer(2 * metrics.density, 0f, metrics.density, Color.argb(Color.alpha(label.color), 0, 0, 0))
        val title = TextUtils.ellipsize(label.text, text, available, TextUtils.TruncateAt.END).toString()
        val inset = minOf(width / 2f, margin + text.measureText(title) / 2)
        val x = (label.x * width).coerceIn(inset, width - inset)
        val font = text.fontMetrics
        val center = (font.top + font.bottom) / 2
        val padding = minOf(height / 2f, margin + (font.bottom - font.top) / 2)
        val y = (label.y * height).coerceIn(padding, height - padding)
        canvas.drawText(title, x, y - center, text)
    }
}
