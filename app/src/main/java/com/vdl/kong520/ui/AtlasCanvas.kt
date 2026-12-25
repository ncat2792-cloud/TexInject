package com.vdl.kong520.ui

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Typeface
import android.view.GestureDetector
import android.view.MotionEvent
import android.view.ScaleGestureDetector
import android.view.View
import com.vdl.kong520.settings.SettingsStore
import org.json.JSONArray
import org.json.JSONObject
import kotlin.math.abs
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.min
import kotlin.math.roundToInt
import kotlin.math.sin

internal enum class AtlasMode(val title: String) { RELIEF("立体"), FLAT("平面斜视"), PLAN("正俯视") }

private const val ISO = 0.7071067811865475
private const val PITCH = 0.56
private const val RISE = 0.18
private const val BLOCKS_PER_CELL = 4.0
private const val MAX_RASTER_DIM = 720
private const val MIN_RASTER_DIM = 160
private const val WORLD_LIMIT = 30_000_000

internal data class AtlasFocus(val world: Long, val layer: Int, val x: Double, val z: Double)

internal class AtlasClue(data: JSONObject) {
    val x = data.getInt("x")
    val z = data.getInt("z")
    val radius = data.getInt("radius")
    val name = data.getString("name")
}

internal class AtlasFrame(val data: JSONObject, val bitmap: Bitmap?) {
    val session = data.getLong("worldSession")
    val editable = data.getBoolean("editable")
    val layer = data.getInt("pageLayer")
    val active = data.getInt("layer")
    val centerX = data.getDouble("centerX")
    val centerZ = data.getDouble("centerZ")
    val referenceY = data.getDouble("referenceY")
    val pixelsPerCell = data.getDouble("pixelsPerCell")
    val rasterWidth = data.getInt("rasterWidth")
    val rasterHeight = data.getInt("rasterHeight")
    val playerX = data.getDouble("x")
    val playerY = data.getDouble("y")
    val playerZ = data.getDouble("z")
    val yaw = data.getDouble("yaw")
    val scenery = data.getString("scenery")
    val layers = data.getJSONArray("layers").ints()
    val clues = data.getJSONArray("clues").let { array -> List(array.length()) { AtlasClue(array.getJSONObject(it)) } }
    val notes = data.getJSONArray("markers").let { array -> List(array.length()) { array.getJSONObject(it) } }

    private fun JSONArray.ints() = IntArray(length()) { getInt(it) }
}

internal class AtlasCanvas(
    context: Context,
    private val icons: AtlasIcons,
    private val dialogOpen: () -> Boolean
) : View(context) {
    var selectedClue: AtlasClue? = null
    var focus: AtlasFocus? = null
        set(value) {
            if (value == null) selectedClue = null
            field = value
            onViewChanged()
            invalidate()
        }
    var frame: AtlasFrame? = null
        set(value) {
            if (focus != null && focus?.world != value?.session) focus = null
            field = value
            invalidate()
        }
    lateinit var mark: (Int, Int, Int, JSONObject?) -> Unit
    lateinit var pick: (JSONObject) -> Unit
    lateinit var zoom: (Int) -> Unit
    var onViewChanged: () -> Unit = {}

    private val settings = SettingsStore.open(context)
    private var atlas = settings.atlas
    var mode = AtlasMode.entries.find { it.name == atlas.mode } ?: AtlasMode.RELIEF
        private set
    val markers get() = atlas.markers
    val avatar get() = atlas.avatar
    val minimap get() = atlas.minimap
    private val fade get() = atlas.fadeMinutes

    fun configure(mode: AtlasMode, markers: Boolean, avatar: Boolean, minutes: Int, minimap: Boolean = this.minimap) {
        val updated = SettingsStore.Atlas(mode.name, markers, avatar, minutes, minimap)
        settings.saveAtlas(updated)
        atlas = updated
        this.mode = mode
        onViewChanged()
        invalidate()
    }

    fun fadeMinutes() = fade

    fun rasterSize(): Pair<Int, Int> {
        val w = width
        val h = height
        if (w <= 0 || h <= 0) return MAX_RASTER_DIM to (MAX_RASTER_DIM * 9 / 16)
        val scale = min(1.0, MAX_RASTER_DIM.toDouble() / maxOf(w, h))
        val rw = maxOf(MIN_RASTER_DIM, (w * scale).roundToInt())
        val rh = maxOf(MIN_RASTER_DIM, (h * scale).roundToInt())
        return rw to rh
    }

    private val density = resources.displayMetrics.density
    private val ink = 0xff382c22.toInt()
    private val bitmapPaint = Paint(Paint.FILTER_BITMAP_FLAG)
    private val dstRect = Rect()
    private val diamond = Path()
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
        textSize = 12 * density
    }
    private val playerPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        strokeJoin = Paint.Join.ROUND
        typeface = Typeface.SERIF
        textSize = 11.5f * density
        textAlign = Paint.Align.CENTER
    }
    private val arrow = Path().apply {
        val radius = 13 * density
        moveTo(0f, -radius)
        lineTo(-radius * .64f, radius * .58f)
        lineTo(0f, radius * .22f)
        lineTo(radius * .64f, radius * .58f)
        close()
    }
    private val iconBox = RectF()

    private fun projectX(sheet: AtlasFrame, blockX: Double, blockZ: Double): Float {
        val dx = (blockX - sheet.centerX) / BLOCKS_PER_CELL
        val dz = (blockZ - sheet.centerZ) / BLOCKS_PER_CELL
        val rx = if (mode == AtlasMode.PLAN) sheet.rasterWidth * 0.5 + sheet.pixelsPerCell * dx
        else sheet.rasterWidth * 0.5 + sheet.pixelsPerCell * (dx - dz) * ISO
        return (rx * width / sheet.rasterWidth).toFloat()
    }

    private fun projectY(sheet: AtlasFrame, blockX: Double, blockZ: Double, y: Double): Float {
        val dx = (blockX - sheet.centerX) / BLOCKS_PER_CELL
        val dz = (blockZ - sheet.centerZ) / BLOCKS_PER_CELL
        val ry = if (mode == AtlasMode.PLAN) {
            sheet.rasterHeight * 0.5 + sheet.pixelsPerCell * dz
        } else {
            val rise = if (mode == AtlasMode.RELIEF) (y - sheet.referenceY) * RISE else 0.0
            sheet.rasterHeight * 0.5 + sheet.pixelsPerCell * ((dx + dz) * ISO * PITCH - rise)
        }
        return (ry * height / sheet.rasterHeight).toFloat()
    }

    private fun screenDx(dx: Double, dz: Double): Double =
        if (mode == AtlasMode.PLAN) dx else (dx - dz) * ISO

    private fun screenDy(dx: Double, dz: Double): Double =
        if (mode == AtlasMode.PLAN) dz else (dx + dz) * ISO * PITCH

    private fun eastCells(rasterDx: Double, rasterDy: Double, ppc: Double): Double =
        if (mode == AtlasMode.PLAN) rasterDx / ppc else (rasterDy / PITCH + rasterDx) / (2.0 * ISO * ppc)

    private fun southCells(rasterDx: Double, rasterDy: Double, ppc: Double): Double =
        if (mode == AtlasMode.PLAN) rasterDy / ppc else (rasterDy / PITCH - rasterDx) / (2.0 * ISO * ppc)

    private val pinch = ScaleGestureDetector(context, object : ScaleGestureDetector.SimpleOnScaleGestureListener() {
        override fun onScale(detector: ScaleGestureDetector): Boolean {
            val factor = detector.scaleFactor
            if (factor in .8f..1.25f) return false
            zoom(if (factor > 1f) -1 else 1)
            return true
        }
    })

    private val gestures = GestureDetector(context, object : GestureDetector.SimpleOnGestureListener() {
        override fun onDown(e: MotionEvent) = true

        override fun onScroll(e1: MotionEvent?, e2: MotionEvent, dx: Float, dy: Float): Boolean {
            val sheet = frame ?: return false
            if (pinch.isInProgress || width <= 0 || height <= 0) return true
            val rdx = dx.toDouble() * sheet.rasterWidth / width
            val rdy = dy.toDouble() * sheet.rasterHeight / height
            val curX = focus?.x ?: sheet.centerX
            val curZ = focus?.z ?: sheet.centerZ
            val nextX = curX + eastCells(rdx, rdy, sheet.pixelsPerCell) * BLOCKS_PER_CELL
            val nextZ = curZ + southCells(rdx, rdy, sheet.pixelsPerCell) * BLOCKS_PER_CELL
            if (nextX in -WORLD_LIMIT.toDouble()..WORLD_LIMIT.toDouble() &&
                nextZ in -WORLD_LIMIT.toDouble()..WORLD_LIMIT.toDouble()) {
                focus = AtlasFocus(sheet.session, sheet.layer, nextX, nextZ)
            }
            return true
        }

        override fun onLongPress(e: MotionEvent) {
            val sheet = frame ?: return
            if (width <= 0 || height <= 0) return
            if (markers) {
                val note = noteAt(sheet, e.x, e.y)
                if (note != null) {
                    mark(note.getInt("x"), note.getInt("y"), note.getInt("z"), note)
                    return
                }
            }
            val rdx = (e.x - width / 2.0) * sheet.rasterWidth / width
            val rdy = (e.y - height / 2.0) * sheet.rasterHeight / height
            pick(JSONObject()
                .put("worldSession", sheet.session)
                .put("layer", sheet.layer)
                .put("centerX", sheet.centerX)
                .put("centerZ", sheet.centerZ)
                .put("referenceY", sheet.referenceY)
                .put("pixelsPerCell", sheet.pixelsPerCell)
                .put("mode", mode.name)
                .put("dx", rdx)
                .put("dy", rdy))
        }
    })

    override fun onTouchEvent(event: MotionEvent): Boolean {
        pinch.onTouchEvent(event)
        return gestures.onTouchEvent(event)
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val sheet = frame
        val bmp = sheet?.bitmap
        if (sheet == null || bmp == null) {
            canvas.drawColor(0xffe6d7b5.toInt())
            return
        }
        dstRect.set(0, 0, width, height)
        canvas.drawBitmap(bmp, null, dstRect, bitmapPaint)
        selectedClue?.let { drawClue(canvas, sheet, it) }
        if (markers) drawNotes(canvas, sheet)
        if (avatar && sheet.layer == sheet.active) drawPlayer(canvas, sheet)
        drawScale(canvas, sheet)
    }

    private fun drawClue(canvas: Canvas, sheet: AtlasFrame, clue: AtlasClue) {
        val cx = projectX(sheet, clue.x.toDouble(), clue.z.toDouble())
        val cy = projectY(sheet, clue.x.toDouble(), clue.z.toDouble(), sheet.referenceY)
        val radiusCells = clue.radius / BLOCKS_PER_CELL
        val scaleX = sheet.pixelsPerCell * width / sheet.rasterWidth
        val scaleY = sheet.pixelsPerCell * height / sheet.rasterHeight
        val leftX = (screenDx(-radiusCells, -radiusCells) * scaleX).toFloat()
        val leftY = (screenDy(-radiusCells, -radiusCells) * scaleY).toFloat()
        val rightX = (screenDx(radiusCells, -radiusCells) * scaleX).toFloat()
        val rightY = (screenDy(radiusCells, -radiusCells) * scaleY).toFloat()
        diamond.rewind()
        diamond.moveTo(cx + leftX, cy + leftY)
        diamond.lineTo(cx + rightX, cy + rightY)
        diamond.lineTo(cx - leftX, cy - leftY)
        diamond.lineTo(cx - rightX, cy - rightY)
        diamond.close()
        paint.style = Paint.Style.STROKE
        paint.strokeWidth = 2 * density
        paint.color = 0xff963e28.toInt()
        canvas.drawPath(diamond, paint)
        canvas.drawCircle(cx, cy, 6 * density, paint)
        paint.style = Paint.Style.FILL
        paint.textAlign = Paint.Align.CENTER
        canvas.drawText(clue.name, cx, cy - 10 * density, paint)
    }

    private fun locateNote(note: JSONObject, sheet: AtlasFrame) {
        val x = note.getInt("x") + 0.5
        val z = note.getInt("z") + 0.5
        val y = note.getInt("y").toDouble()
        val px = projectX(sheet, x, z)
        val py = projectY(sheet, x, z, y)
        val half = 9 * density
        iconBox.set(px - half, py - half, px + half, py + half)
    }

    private fun noteAt(sheet: AtlasFrame, sx: Float, sy: Float): JSONObject? {
        for (note in sheet.notes.asReversed()) {
            if (note.getInt("layer") != sheet.layer) continue
            locateNote(note, sheet)
            if (iconBox.contains(sx, sy)) return note
        }
        return null
    }

    private fun drawNotes(canvas: Canvas, sheet: AtlasFrame) {
        paint.textAlign = Paint.Align.LEFT
        for (note in sheet.notes) {
            if (note.getInt("layer") != sheet.layer) continue
            locateNote(note, sheet)
            val px = iconBox.centerX()
            val py = iconBox.centerY()
            val image = icons.image(note.getString("icon"))
            if (image != null) canvas.drawBitmap(image, null, iconBox, paint)
            val label = note.getString("name")
            paint.color = 0xfffcf2d6.toInt()
            paint.strokeWidth = density * 2.5f
            paint.style = Paint.Style.STROKE
            canvas.drawText(label, px + 11 * density, py + 4 * density, paint)
            paint.style = Paint.Style.FILL
            paint.color = ink
            canvas.drawText(label, px + 11 * density, py + 4 * density, paint)
        }
    }

    private fun drawPlayer(canvas: Canvas, sheet: AtlasFrame) {
        val px = projectX(sheet, sheet.playerX, sheet.playerZ)
        val py = projectY(sheet, sheet.playerX, sheet.playerZ, sheet.playerY)
        val margin = 16 * density
        if (px < -margin || px > width + margin || py < -margin || py > height + margin) return
        val angle = Math.toRadians(sheet.yaw)
        val east = -sin(angle)
        val south = cos(angle)
        val heading = atan2(screenDx(east, south), -screenDy(east, south))
        canvas.save()
        canvas.translate(px, py)
        canvas.rotate(Math.toDegrees(heading).toFloat())
        canvas.save()
        canvas.translate(0f, 1.2f * density)
        playerPaint.color = 0x38000000
        canvas.drawPath(arrow, playerPaint)
        canvas.restore()
        playerPaint.style = Paint.Style.STROKE
        playerPaint.color = 0xffe3caa0.toInt()
        playerPaint.strokeWidth = 2.6f * density
        canvas.drawPath(arrow, playerPaint)
        playerPaint.style = Paint.Style.FILL
        playerPaint.color = 0xff3f5e3b.toInt()
        canvas.drawPath(arrow, playerPaint)
        playerPaint.style = Paint.Style.STROKE
        playerPaint.color = 0xff7a5a3a.toInt()
        playerPaint.strokeWidth = .9f * density
        canvas.drawPath(arrow, playerPaint)
        playerPaint.style = Paint.Style.FILL
        canvas.restore()
        if (sheet.scenery.isNotEmpty() && !dialogOpen()) drawScenery(canvas, sheet.scenery, px, py)
    }

    private fun drawScenery(canvas: Canvas, line: String, x: Float, y: Float) {
        val top = y - 38 * density
        val bottom = top + 23 * density
        if (top < 4 * density || bottom > height) return
        val half = playerPaint.measureText(line) / 2 + 9 * density
        val minCenter = 8 * density + half
        val maxCenter = width - 8 * density - half
        if (minCenter > maxCenter) return
        val center = min(maxCenter, maxOf(minCenter, x))
        val radius = 9 * density
        iconBox.set(center - half, top, center + half, bottom)
        playerPaint.color = 0x26000000
        canvas.save()
        canvas.translate(0f, density)
        canvas.drawRoundRect(iconBox, radius, radius, playerPaint)
        canvas.restore()
        playerPaint.color = 0xf2ddc195.toInt()
        canvas.drawRoundRect(iconBox, radius, radius, playerPaint)
        playerPaint.style = Paint.Style.STROKE
        playerPaint.strokeWidth = density
        playerPaint.color = 0xff7a5a3a.toInt()
        canvas.drawRoundRect(iconBox, radius, radius, playerPaint)
        playerPaint.style = Paint.Style.FILL
        playerPaint.color = 0xff2b1d12.toInt()
        val baseline = iconBox.centerY() - (playerPaint.ascent() + playerPaint.descent()) / 2
        canvas.drawText(line, center, baseline, playerPaint)
    }

    private fun drawScale(canvas: Canvas, sheet: AtlasFrame) {
        val margin = 12 * density
        val compassBottom = height - margin - 26 * density
        val compassTop = compassBottom - 26 * density
        paint.color = 0xddf7efda.toInt()
        canvas.drawRoundRect(margin, compassTop, margin + 40 * density, compassBottom, 4 * density, 4 * density, paint)
        paint.textAlign = Paint.Align.CENTER
        paint.color = ink
        val north = if (mode == AtlasMode.PLAN) "↑ 北" else "↗ 北"
        canvas.drawText(north, margin + 20 * density, compassBottom - 9 * density, paint)
        val unitPx = (sheet.pixelsPerCell * width / sheet.rasterWidth).toFloat()
        val line = 4 * unitPx
        paint.strokeWidth = 2 * density
        canvas.drawLine(margin, height - margin, margin + line, height - margin, paint)
        paint.textAlign = Paint.Align.LEFT
        canvas.drawText("16 格", margin, height - margin - 4 * density, paint)
    }
}
