package com.vdl.kong520.web

import android.annotation.SuppressLint
import android.app.Activity
import android.os.Handler
import android.os.Looper
import android.os.VibrationEffect
import android.os.Vibrator
import android.util.Log
import android.view.MotionEvent
import android.view.View
import android.webkit.JavascriptInterface
import android.widget.FrameLayout
import com.vdl.kong520.ui.KraftToast
import org.json.JSONObject
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import kotlin.math.abs

internal class SubContainers(
    private val activity: Activity,
    private val origin: TrustedWebOrigin,
    private val createBridge: (WebPolicy) -> JsBridge,
    private val event: (String, String) -> Unit
) {
    private class Body(activity: Activity) : FrameLayout(activity) {
        var clickThrough = false
        override fun dispatchTouchEvent(event: MotionEvent): Boolean =
            if (clickThrough) false else super.dispatchTouchEvent(event)
    }
    private class Container(val overlay: FrameLayout, val body: Body, val page: WebPage, var draggable: Boolean) {
        var visible = true
        var cancelDrag: () -> Unit = {}
    }
    private val main = Handler(Looper.getMainLooper())
    private val decor = activity.window.decorView as FrameLayout
    private val containers = linkedMapOf<String, Container>()
    private var resumed = false
    @Volatile var states = "{}"
        private set

    fun create(name: String?, width: Int, height: Int, draggable: Boolean, url: String?, xPercent: Int, yPercent: Int) {
        if (name.isNullOrEmpty()) { message("容器名不能为空"); return }
        if (url.isNullOrEmpty()) { message("URL不能为空"); return }
        if (!validSize(width, height) || !origin.permits(url)) return
        close(name)
        val overlay = FrameLayout(activity)
        val body = Body(activity)
        val page = WebPage(activity, url, createBridge, ready = {}, failed = { message(it) }, subContainer = true)
        val container = Container(overlay, body, page, draggable)
        page.view.setOnLongClickListener { true }
        page.view.isHapticFeedbackEnabled = false
        page.view.addJavascriptInterface(SubBridge(name, container), "SubJsBridge")
        body.addView(page.view, FrameLayout.LayoutParams(-1, -1))
        val metrics = activity.resources.displayMetrics
        val position = FrameLayout.LayoutParams(width, height)
        position.leftMargin = (metrics.widthPixels - width) / 2
        position.topMargin = (metrics.heightPixels - height) / 2
        overlay.addView(body, position)
        decor.addView(overlay, FrameLayout.LayoutParams(-1, -1))
        containers[name] = container
        if (xPercent in 0..100 && yPercent in 0..100) move(name, xPercent, yPercent)
        configureDrag(container)
        publish("containerCreated", name)
        page.load(url)
        if (!resumed) page.view.onPause()
    }

    fun close(name: String?, reportMissing: Boolean = false) {
        val container = containers.remove(name)
        if (container == null) {
            if (reportMissing && !name.isNullOrEmpty()) message("容器不存在: $name")
            return
        }
        container.cancelDrag()
        decor.removeView(container.overlay)
        container.page.close()
        publish("containerClosed", name!!)
        if (reportMissing) message("容器已关闭: $name")
    }

    fun visible(name: String?, value: Boolean) {
        val container = containers[name] ?: return
        container.visible = value
        container.overlay.visibility = if (value) View.VISIBLE else View.INVISIBLE
        if (value && resumed) container.page.view.onResume() else container.page.view.onPause()
        publish(if (value) "containerShown" else "containerHidden", name!!)
    }

    fun info(name: String?): String {
        if (name.isNullOrEmpty()) return "{}"
        if (Looper.myLooper() == Looper.getMainLooper()) return readInfo(name)
        var result = "{}"
        val completed = CountDownLatch(1)
        main.post { try { result = readInfo(name) } finally { completed.countDown() } }
        try { completed.await(1, TimeUnit.SECONDS) }
        catch (_: InterruptedException) { Thread.currentThread().interrupt() }
        return result
    }

    fun resize(name: String?, width: Int, height: Int) {
        if (!validSize(width, height)) return
        val container = find(name) ?: return
        val body = container.body
        val position = body.layoutParams as FrameLayout.LayoutParams
        position.leftMargin += body.translationX.toInt()
        position.topMargin += body.translationY.toInt()
        position.width = width
        position.height = height
        body.translationX = 0f
        body.translationY = 0f
        confine(position)
        body.layoutParams = position
    }

    fun move(name: String?, xPercent: Int, yPercent: Int) {
        val container = find(name) ?: return
        val position = container.body.layoutParams as FrameLayout.LayoutParams
        val metrics = activity.resources.displayMetrics
        // Legacy JS positioning contract clamps percentage coordinates to [0, 100].
        position.leftMargin = (metrics.widthPixels * xPercent.coerceIn(0, 100) / 100.0).toInt() - position.width / 2
        position.topMargin = (metrics.heightPixels * yPercent.coerceIn(0, 100) / 100.0).toInt() - position.height / 2
        container.body.translationX = 0f
        container.body.translationY = 0f
        confine(position)
        container.body.layoutParams = position
    }

    fun draggable(name: String?, value: Boolean) {
        val container = find(name) ?: return
        container.draggable = value
        configureDrag(container)
    }

    fun load(name: String?, url: String?) {
        if (url.isNullOrBlank() || !origin.permits(url)) return
        find(name)?.page?.load(url)
    }

    fun clickThrough(name: String?, value: Boolean) {
        val container = find(name) ?: return
        container.cancelDrag()
        container.body.clickThrough = value
        container.page.view.apply {
            isClickable = !value
            isFocusable = !value
            isFocusableInTouchMode = !value
            if (value) clearFocus()
        }
    }

    fun pause() {
        resumed = false
        containers.values.forEach { it.cancelDrag(); it.page.view.onPause() }
    }
    fun resume() {
        resumed = true
        containers.values.filter { it.visible }.forEach { it.page.view.onResume() }
    }
    fun close() { containers.keys.toList().forEach { close(it) } }

    private fun find(name: String?): Container? {
        if (name.isNullOrEmpty()) return null
        return containers[name].also { if (it == null) message("容器不存在: $name") }
    }

    private fun readInfo(name: String): String {
        val container = containers[name] ?: return "{}"
        val body = container.body
        val position = body.layoutParams as FrameLayout.LayoutParams
        return JSONObject().put("name", name).put("width", position.width).put("height", position.height)
            .put("visible", container.visible).put("draggable", container.draggable)
            .put("clickThrough", body.clickThrough).put("x", position.leftMargin).put("y", position.topMargin)
            .put("translationX", body.translationX.toDouble()).put("translationY", body.translationY.toDouble())
            .put("url", container.page.view.url ?: "").toString()
    }

    private fun confine(position: FrameLayout.LayoutParams) {
        val metrics = activity.resources.displayMetrics
        position.leftMargin = position.leftMargin.coerceIn(0, (metrics.widthPixels - position.width).coerceAtLeast(0))
        position.topMargin = position.topMargin.coerceIn(0, (metrics.heightPixels - position.height).coerceAtLeast(0))
    }

    private fun validSize(width: Int, height: Int): Boolean {
        if (width > 0 && height > 0) return true
        message("宽高必须大于0")
        return false
    }

    private fun publish(eventName: String, name: String) {
        states = JSONObject().also { json -> containers.forEach { (key, value) -> json.put(key, value.visible) } }.toString()
        event(eventName, name)
    }

    @SuppressLint("ClickableViewAccessibility")
    private fun configureDrag(container: Container) {
        container.cancelDrag()
        val web = container.page.view
        web.setOnTouchListener(null)
        if (!container.draggable) return
        var downX = 0f
        var downY = 0f
        var held = false
        var dragging = false
        val hold = Runnable {
            held = true
            val vibrator = activity.getSystemService(Vibrator::class.java)
            if (vibrator.hasVibrator()) vibrator.vibrate(VibrationEffect.createOneShot(30, VibrationEffect.DEFAULT_AMPLITUDE))
        }
        fun finish() {
            main.removeCallbacks(hold)
            val body = container.body
            val position = body.layoutParams as FrameLayout.LayoutParams
            position.leftMargin += body.translationX.toInt()
            position.topMargin += body.translationY.toInt()
            body.translationX = 0f
            body.translationY = 0f
            body.layoutParams = position
            held = false
            dragging = false
        }
        container.cancelDrag = ::finish
        web.setOnTouchListener { _, motion ->
            when (motion.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    finish()
                    downX = motion.rawX
                    downY = motion.rawY
                    main.postDelayed(hold, 500)
                    false
                }
                MotionEvent.ACTION_MOVE -> {
                    val dx = motion.rawX - downX
                    val dy = motion.rawY - downY
                    if (!held) {
                        if (abs(dx) > 10 || abs(dy) > 10) main.removeCallbacks(hold)
                        false
                    } else {
                        dragging = true
                        container.body.translationX = dx
                        container.body.translationY = dy
                        true
                    }
                }
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> dragging.also { finish() }
                else -> false
            }
        }
    }

    private fun message(text: String) { KraftToast.show(activity, text) }

    private inner class SubBridge(@get:JavascriptInterface val name: String, private val container: Container) {
        private fun post(action: () -> Unit) {
            main.post { if (containers[name] === container) action() }
        }
        @JavascriptInterface fun log(message: String) { Log.d("SubContainer_$name", message) }
        @JavascriptInterface fun close() = post { close(name) }
        @JavascriptInterface fun hide() = post { visible(name, false) }
        @JavascriptInterface fun show() = post { visible(name, true) }
    }
}
