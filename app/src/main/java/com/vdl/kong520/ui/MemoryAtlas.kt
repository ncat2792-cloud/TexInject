package com.vdl.kong520.ui

import android.app.Activity
import android.graphics.Bitmap
import android.os.Handler
import android.os.Looper
import android.view.Choreographer
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.feature.FeatureRegistry
import com.vdl.kong520.settings.SettingsStore
import org.json.JSONArray
import org.json.JSONObject
import java.nio.ByteBuffer
import java.util.concurrent.Executors

private const val ATLAS_POLL_MS = 220L

internal class MemoryAtlas(
    private val activity: Activity,
    private val hidePanel: () -> Unit,
    private val message: (String) -> Unit
) {
    private val main = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadExecutor()
    private val icons = AtlasIcons(activity, worker)
    private val minimap = AtlasMinimapOverlay(activity, icons)
    private val worldMarkers = AtlasWorldMarkerOverlay(activity, icons)
    private val emptyRequest = JSONObject()
    private val bitmapPool = arrayOfNulls<Bitmap>(2)
    private var bitmapSlot = 0
    private var panel: AtlasPanel? = null
    private var resumed = false
    private var closed = false
    private var active = false
    private var pending = false
    private var worldMarkerScheduled = false
    private var dirtyView = false
    private var iconsLoaded = false
    private val survey = Runnable { record(surveyWorld = true) }
    private val worldMarkerFrame = Choreographer.FrameCallback { frameTimeNanos ->
        worldMarkerScheduled = false
        renderWorldMarkerFrame(frameTimeNanos)
    }

    fun enabled() = FeatureRegistry.query("memoryAtlas").getBoolean("enabled")

    fun open() = command("enable", JSONObject()) {
        active = true
        hidePanel()
        minimap.hide()
        stopWorldMarkers()
        if (panel == null) {
            val book = AtlasPanel(activity, icons, ::saveIcon, ::edit, ::onViewChanged, ::pick)
            panel = book
            book.setOnDismissListener {
                if (panel === book) panel = null
                if (!closed) {
                    command("flush", JSONObject()) {}
                    schedule()
                    scheduleWorldMarkers()
                }
            }
            book.show()
            loadIcons { book.window!!.decorView.invalidate() }
        }
        schedule()
    }

    fun toggle() = command("toggle", JSONObject()) { state ->
        active = state.getBoolean("enabled")
        if (active) {
            loadIcons {}
            schedule()
            scheduleWorldMarkers()
        } else {
            main.removeCallbacks(survey)
            minimap.hide()
            stopWorldMarkers()
            panel?.dismiss()
        }
    }

    private fun loadIcons(onDone: () -> Unit) {
        command("icons", JSONObject()) { library ->
            iconsLoaded = true
            icons.load(library)
            onDone()
        }
    }

    private fun onViewChanged() {
        if (!resumed || closed || panel == null) return
        if (pending) {
            dirtyView = true
            return
        }
        main.removeCallbacks(survey)
        record(surveyWorld = false)
    }

    private fun pick(request: JSONObject, done: (Int, Int, Int) -> Unit) {
        command("pick", request) { result ->
            if (result.getBoolean("found")) {
                done(result.getInt("x"), result.getInt("y"), result.getInt("z"))
            }
        }
    }

    private fun edit(action: String, data: JSONObject) = command(action, data) { schedule() }

    private fun saveIcon(pixels: IntArray, select: (String) -> Unit) {
        val input = JSONObject().put("pixels", JSONArray(pixels.toList()))
        command("addIcon", input) { result -> select(result.getString("key")) }
    }

    private fun command(action: String, input: JSONObject, done: (JSONObject) -> Unit) {
        worker.execute {
            try {
                val result = FeatureRegistry.action("memoryAtlas", action, input)
                main.post { if (!closed) done(result) }
            } catch (error: NativeFailure) {
                main.post { if (!closed) message(error.message!!) }
            }
        }
    }

    private fun schedule() {
        main.removeCallbacks(survey)
        if (resumed && !pending) main.post(survey)
    }

    private fun scheduleWorldMarkers() {
        if (resumed && !closed && active && panel == null && !worldMarkerScheduled) {
            worldMarkerScheduled = true
            Choreographer.getInstance().postFrameCallback(worldMarkerFrame)
        }
    }

    private fun stopWorldMarkers() {
        if (worldMarkerScheduled) {
            Choreographer.getInstance().removeFrameCallback(worldMarkerFrame)
            worldMarkerScheduled = false
        }
        worldMarkers.hide()
    }

    private fun renderWorldMarkerFrame(frameTimeNanos: Long) {
        if (!resumed || closed || !active || panel != null || !SettingsStore.open(activity).atlas.markers) {
            worldMarkers.hide()
            return
        }
        // worldMarkers reads cached markers + presented camera via binary ByteBuffer to avoid VSYNC JSON churn.
        val (_, raw) = try {
            FeatureRegistry.actionBinary("memoryAtlas", "worldMarkers", emptyRequest)
        } catch (_: NativeFailure) {
            worldMarkers.hide()
            return
        }
        worldMarkers.render(raw, frameTimeNanos)
        scheduleWorldMarkers()
    }

    private fun decodeBitmap(data: JSONObject, bytes: ByteBuffer): Bitmap? {
        if (!data.has("rasterWidth") || !data.has("rasterHeight")) return null
        val w = data.getInt("rasterWidth")
        val h = data.getInt("rasterHeight")
        if (w <= 0 || h <= 0 || bytes.remaining() < w * h * 4) return null
        bytes.rewind()
        // Double-buffer reusable Bitmaps so worker writes never race the UI thread drawing the prior frame.
        val slot = bitmapSlot
        bitmapSlot = slot xor 1
        val existing = bitmapPool[slot]
        val target = if (existing != null && !existing.isRecycled && existing.width == w && existing.height == h) {
            existing
        } else {
            Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888).also { bitmapPool[slot] = it }
        }
        target.copyPixelsFromBuffer(bytes)
        return target
    }

    private fun record(surveyWorld: Boolean) {
        val target = panel
        val showMini = target == null && SettingsStore.open(activity).atlas.minimap
        val request = when {
            target != null -> target.request(survey = surveyWorld)
            showMini -> minimap.request()
            else -> JSONObject()
        }
        pending = true
        dirtyView = false
        worker.execute {
            try {
                val data: JSONObject
                val bitmap: Bitmap?
                if (target != null || showMini) {
                    val (meta, raw) = FeatureRegistry.actionBinary("memoryAtlas", "render", request)
                    data = meta
                    bitmap = decodeBitmap(meta, raw)
                } else {
                    data = FeatureRegistry.action("memoryAtlas", "record", request)
                    bitmap = null
                }
                val frame = if (target != null && data.getBoolean("ready") && bitmap != null) AtlasFrame(data, bitmap) else null
                main.post {
                    pending = false
                    if (!resumed || closed) return@post
                    active = data.getBoolean("enabled")
                    if (target != null && target === panel) {
                        minimap.hide()
                        stopWorldMarkers()
                        if (frame != null) target.render(frame)
                        else target.waiting(data.getString("reason"))
                    } else if (showMini && panel == null) {
                        minimap.render(data, bitmap)
                    } else {
                        minimap.hide()
                    }
                    if (!active) {
                        minimap.hide()
                        stopWorldMarkers()
                        return@post
                    }
                    if (!iconsLoaded) loadIcons {}
                    if (panel == null) scheduleWorldMarkers()
                    if (dirtyView && panel != null) {
                        record(surveyWorld = false)
                    } else {
                        main.postDelayed(survey, ATLAS_POLL_MS)
                    }
                }
            } catch (error: NativeFailure) {
                main.post {
                    pending = false
                    if (!resumed || closed) return@post
                    main.removeCallbacks(survey)
                    minimap.hide()
                    stopWorldMarkers()
                    if (error.code == "atlas_disabled") {
                        active = false
                        return@post
                    }
                    panel?.waiting(error.message!!)
                    command("disable", JSONObject()) { panel?.dismiss() }
                    message(error.message!!)
                }
            }
        }
    }

    fun resume() {
        resumed = true
        worker.execute {
            try {
                val isOn = enabled()
                main.post {
                    if (closed) return@post
                    active = isOn
                    if (isOn) {
                        if (!iconsLoaded) loadIcons {}
                        schedule()
                        scheduleWorldMarkers()
                    }
                }
            } catch (error: NativeFailure) {
                main.post { if (!closed) message(error.message!!) }
            }
        }
    }

    fun pause() {
        resumed = false
        main.removeCallbacks(survey)
        minimap.hide()
        stopWorldMarkers()
        command("pause", JSONObject()) {}
    }

    fun close() {
        closed = true
        main.removeCallbacks(survey)
        minimap.hide()
        stopWorldMarkers()
        panel?.dismiss()
        worker.execute { FeatureRegistry.action("memoryAtlas", "pause") }
        worker.shutdown()
    }
}
