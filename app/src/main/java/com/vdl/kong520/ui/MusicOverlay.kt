@file:Suppress("DEPRECATION")

package com.vdl.kong520.ui

import android.annotation.SuppressLint
import android.app.Activity
import android.content.res.ColorStateList
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.BitmapShader
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Point
import android.graphics.Shader
import android.graphics.Typeface
import android.graphics.drawable.ClipDrawable
import android.graphics.drawable.ColorDrawable
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.LayerDrawable
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.os.VibrationEffect
import android.os.Vibrator
import android.text.TextUtils
import android.util.Base64
import android.util.Log
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.webkit.JavascriptInterface
import android.webkit.WebSettings
import android.webkit.WebView
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.PopupWindow
import android.widget.SeekBar
import android.widget.TextView
import com.vdl.kong520.app.ModuleConfig
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.nativeData
import com.vdl.kong520.web.MusicHttpBridge
import com.vdl.kong520.web.MusicWebClient
import org.json.JSONObject
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.ThreadPoolExecutor
import java.util.concurrent.TimeUnit
import kotlin.math.abs
import kotlin.math.sqrt

/** The Activity owns windows and decoding. Native owns cover requests and cancellation. */
@SuppressLint("SetJavaScriptEnabled", "ClickableViewAccessibility")
internal class MusicOverlay(private val activity: Activity) : SensorEventListener {
    companion object {
        private var x = 100
        private var y = 300
    }

    private val main = Handler(Looper.getMainLooper())
    private val worker = ThreadPoolExecutor(1, 1, 30, TimeUnit.SECONDS, LinkedBlockingQueue<Runnable>())
        .apply { allowCoreThreadTimeOut(true) }
    private val sensor = activity.getSystemService(SensorManager::class.java)
    private val shake = MusicShake()
    private val decor = activity.window.decorView
    private var closed = false
    private var hidden = false
    private var showingSong = false
    private var selectedCover = ""
    private var lastLyric = ""
    private var web: WebView? = null
    private var client: MusicWebClient? = null
    private var panel: PopupWindow? = null
    private var entry: PopupWindow? = null
    private var song: PopupWindow? = null
    private lateinit var title: TextView
    private lateinit var lyric: TextView
    private lateinit var progress: SeekBar
    private lateinit var cover: ImageView

    fun start() {
        main.postDelayed({ if (!closed) create() }, 200)
    }

    private fun create() {
        val page = WebView(activity)
        web = page
        page.settings.apply {
            javaScriptEnabled = true
            domStorageEnabled = true
            mixedContentMode = WebSettings.MIXED_CONTENT_ALWAYS_ALLOW
        }
        page.addJavascriptInterface(MusicBridge(), "JsBridge")
        val url = ModuleConfig.read(activity).values.optString("Music", "http://music.infinitex.icu/")
        val musicClient = MusicWebClient(url) { MusicHttpBridge.inject(it) }
        page.addJavascriptInterface(MusicHttpBridge(musicClient.ticket, url), MusicHttpBridge.INTERFACE_NAME)
        client = musicClient.also { page.webViewClient = it }
        val root = FrameLayout(activity)
        root.addView(page, FrameLayout.LayoutParams(-1, -1))
        ModuleAppearance.observe(root) {
            root.setBackgroundColor(if (KraftSurface.dark(activity)) 0xff31261e.toInt() else Color.TRANSPARENT)
        }
        val size = screen()
        panel = popup(root, size.x, size.y, true).apply {
            setAttachedInDecor(false)
            isClippingEnabled = false
            setOnDismissListener { if (!closed) showFloating() }
        }
        val note = object : View(activity) {
            private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
            private val tail = Path().apply {
                moveTo(12.5f, 4f)
                cubicTo(12.5f, 4f, 20f, 3f, 20f, 8f)
                cubicTo(20f, 11f, 15f, 12f, 12.5f, 9f)
            }
            override fun onDraw(canvas: Canvas) {
                super.onDraw(canvas)
                canvas.save()
                canvas.translate((width - dp(24)) / 2f, (height - dp(24)) / 2f)
                canvas.scale(dp(24) / 24f, dp(24) / 24f)
                paint.color = KraftSurface.primary(activity)
                paint.style = Paint.Style.FILL
                canvas.drawCircle(9f, 17f, 4f, paint)
                paint.style = Paint.Style.STROKE
                paint.strokeWidth = 2f
                paint.strokeCap = Paint.Cap.ROUND
                canvas.drawLine(12.5f, 16f, 12.5f, 4f, paint)
                canvas.drawPath(tail, paint)
                canvas.restore()
            }
        }
        style(note)
        entry = popup(note, dp(45), dp(45))
        draggable(note, entry!!)
        showFloating()
        sensor?.getDefaultSensor(Sensor.TYPE_ACCELEROMETER)?.let {
            sensor.registerListener(this, it, SensorManager.SENSOR_DELAY_UI)
        }
        page.loadUrl(url)
    }

    private fun createSong() {
        val root = LinearLayout(activity).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(10), dp(8), dp(10), dp(8))
        }
        style(root)
        val info = LinearLayout(activity).apply { orientation = LinearLayout.VERTICAL }
        title = label(11f).apply { typeface = Typeface.create("sans-serif-medium", Typeface.BOLD) }
        lyric = label(10f).apply { text = "..." }
        ModuleAppearance.observe(root) {
            title.setTextColor(KraftSurface.title(activity))
            lyric.setTextColor(if (KraftSurface.dark(activity)) 0xffe28a72.toInt() else 0xff9e3326.toInt())
        }
        info.addView(title)
        info.addView(lyric)
        progress = SeekBar(activity).apply {
            max = 100
            background = null
            splitTrack = false
            setPadding(dp(4), dp(4), dp(4), dp(4))
            thumb = GradientDrawable().apply {
                shape = GradientDrawable.OVAL
                setSize(dp(5), dp(5))
                setColor(0xff9e3326.toInt())
            }
        }
        val track = GradientDrawable().apply { cornerRadius = dp(4).toFloat() }
        val fill = GradientDrawable().apply { cornerRadius = dp(4).toFloat() }
        progress.progressDrawable = LayerDrawable(arrayOf(track, ClipDrawable(fill, Gravity.START, ClipDrawable.HORIZONTAL))).apply {
            setId(0, android.R.id.background)
            setId(1, android.R.id.progress)
        }
        ModuleAppearance.observe(progress) {
            val dark = KraftSurface.dark(activity)
            track.setColor(if (dark) 0xff4a3a2d.toInt() else 0xffb08a58.toInt())
            fill.setColor(KraftSurface.primary(activity))
            progress.thumbTintList = ColorStateList.valueOf(if (dark) 0xffc89b54.toInt() else 0xffa87d38.toInt())
        }
        progress.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(bar: SeekBar, value: Int, fromUser: Boolean) {
                if (fromUser) web!!.evaluateJavascript("if(audio.duration) audio.currentTime=${value / 100.0}*audio.duration;", null)
            }
            override fun onStartTrackingTouch(bar: SeekBar) = Unit
            override fun onStopTrackingTouch(bar: SeekBar) = Unit
        })
        info.addView(progress, LinearLayout.LayoutParams(-1, dp(16)).apply { topMargin = dp(4) })
        root.addView(info, LinearLayout.LayoutParams(0, -2, 1f))
        cover = ImageView(activity).apply { scaleType = ImageView.ScaleType.CENTER_CROP }
        root.addView(cover, LinearLayout.LayoutParams(dp(40), dp(40)).apply { leftMargin = dp(8) })
        song = popup(root, dp(175), dp(65))
        draggable(root, song!!)
    }

    private fun updateSong(name: String?, artist: String?, address: String?) {
        if (song == null) createSong()
        title.text = "$name - $artist"
        lyric.text = "..."
        cover.setImageDrawable(null)
        lastLyric = ""
        showingSong = true
        showFloating()
        try {
            val ticket = nativeData(Native.action("music", "selectCover",
                JSONObject().put("url", address.orEmpty()).toString())).getString("ticket")
            selectedCover = ticket
            worker.queue.clear()
            worker.execute {
                try {
                    val result = nativeData(Native.action("music", "cover", JSONObject().put("ticket", ticket).toString()))
                    val bitmap = decodeCover(Base64.decode(result.getString("body"), Base64.DEFAULT))
                    main.post {
                        if (closed || ticket != selectedCover) bitmap.recycle()
                        else cover.setImageBitmap(bitmap)
                    }
                } catch (error: NativeFailure) {
                    if (error.code != "cancelled") Log.d("InfiniteTexture", "音乐封面加载失败", error)
                } catch (error: IllegalArgumentException) {
                    Log.d("InfiniteTexture", "音乐封面解码失败", error)
                } catch (error: IllegalStateException) {
                    Log.d("InfiniteTexture", "音乐封面解码失败", error)
                }
            }
        } catch (error: NativeFailure) {
            Log.d("InfiniteTexture", "音乐封面选择失败", error)
        }
    }

    private fun decodeCover(bytes: ByteArray): Bitmap {
        val options = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(bytes, 0, bytes.size, options)
        val width = options.outWidth
        val height = options.outHeight
        require(width in 1..16384 && height in 1..16384 && width.toLong() * height <= 64L * 1024 * 1024) { "封面尺寸无效" }
        val edge = minOf(2048, dp(40))
        options.inSampleSize = 1
        while ((width + options.inSampleSize - 1) / options.inSampleSize > edge ||
            (height + options.inSampleSize - 1) / options.inSampleSize > edge) options.inSampleSize *= 2
        options.inJustDecodeBounds = false
        options.inScaled = false
        options.inPreferredConfig = Bitmap.Config.ARGB_8888
        val source = requireNotNull(BitmapFactory.decodeByteArray(bytes, 0, bytes.size, options)) { "封面解码失败" }
        val rounded = Bitmap.createBitmap(source.width, source.height, Bitmap.Config.ARGB_8888)
        val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply { shader = BitmapShader(source, Shader.TileMode.CLAMP, Shader.TileMode.CLAMP) }
        val radius = minOf(dp(10).toFloat(), minOf(source.width, source.height) / 2f)
        Canvas(rounded).drawRoundRect(0f, 0f, source.width.toFloat(), source.height.toFloat(), radius, radius, paint)
        source.recycle()
        return rounded
    }

    private fun showPanel() {
        panel!!.showAtLocation(decor, Gravity.TOP or Gravity.START, 0, 0)
        entry!!.dismiss()
        song?.dismiss()
    }

    private fun showFloating() {
        if (hidden || panel!!.isShowing) return
        val active = if (showingSong) song else entry
        val other = if (showingSong) entry else song
        other?.dismiss()
        if (active?.isShowing == false) active.showAtLocation(decor, Gravity.TOP or Gravity.START, x, y)
    }

    private fun hidePanel() {
        panel!!.dismiss()
        showFloating()
    }

    override fun onSensorChanged(event: SensorEvent) {
        val values = event.values
        val force = sqrt(values[0] * values[0] + values[1] * values[1] + values[2] * values[2]) / SensorManager.GRAVITY_EARTH
        if (!shake.accept(force, SystemClock.elapsedRealtime())) return
        if (panel!!.isShowing) hidePanel()
        else {
            hidden = !hidden
            if (hidden) { entry!!.dismiss(); song?.dismiss() }
            else showFloating()
        }
    }

    override fun onAccuracyChanged(sensor: Sensor, accuracy: Int) = Unit

    private fun draggable(view: View, popup: PopupWindow) {
        var downX = 0f
        var downY = 0f
        var started = 0L
        var dragging = false
        var longPress = false
        var startX = 0
        var startY = 0
        val press = Runnable { longPress = true; vibrate() }
        view.setOnTouchListener { _, event ->
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    downX = event.rawX
                    downY = event.rawY
                    started = SystemClock.uptimeMillis()
                    dragging = false
                    longPress = false
                    main.postDelayed(press, 500)
                }
                MotionEvent.ACTION_MOVE -> {
                    if (!longPress) {
                        if (abs(event.rawX - downX) > 10 || abs(event.rawY - downY) > 10) main.removeCallbacks(press)
                    } else {
                        if (!dragging) {
                            dragging = true
                            startX = x
                            startY = y
                            downX = event.rawX
                            downY = event.rawY
                            vibrate()
                        }
                        val size = screen()
                        x = maxOf(0, minOf(startX + (event.rawX - downX).toInt(), size.x - view.width))
                        y = maxOf(dp(24), minOf(startY + (event.rawY - downY).toInt(), size.y - view.height - dp(48)))
                        popup.update(x, y, -1, -1)
                    }
                }
                MotionEvent.ACTION_UP -> {
                    main.removeCallbacks(press)
                    if (!dragging && !longPress && SystemClock.uptimeMillis() - started < 200) showPanel()
                }
                MotionEvent.ACTION_CANCEL -> main.removeCallbacks(press)
            }
            true
        }
    }

    private fun vibrate() {
        val vibrator = activity.getSystemService(Vibrator::class.java) ?: return
        if (!vibrator.hasVibrator()) return
        try { vibrator.vibrate(VibrationEffect.createOneShot(30, VibrationEffect.DEFAULT_AMPLITUDE)) }
        catch (error: SecurityException) { Log.d("InfiniteTexture", "宿主未授予震动权限", error) }
    }

    private fun label(size: Float) = TextView(activity).apply {
        textSize = size
        setSingleLine(true)
        ellipsize = TextUtils.TruncateAt.END
    }

    private fun popup(view: View, width: Int, height: Int, focusable: Boolean = false) =
        PopupWindow(view, width, height, focusable).apply { setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT)) }

    private fun style(view: View) {
        view.background = KraftSurface(activity)
        ModuleAppearance.observe(view) { view.background.invalidateSelf(); view.invalidate() }
    }

    private fun screen() = Point().also { activity.windowManager.defaultDisplay.getRealSize(it) }
    private fun dp(value: Int) = (value * activity.resources.displayMetrics.density).toInt()
    private fun post(action: () -> Unit) { main.post { if (!closed) action() } }

    internal inner class MusicBridge {
        @JavascriptInterface
        fun updateMusicInfo(name: String?, artist: String?, coverUrl: String?) = post { updateSong(name, artist, coverUrl) }

        @JavascriptInterface
        fun updateProgress(value: Int) = post { if (song != null) progress.progress = value }

        @JavascriptInterface
        fun updateLyric(value: String?) = post {
            if (song != null && !value.isNullOrEmpty() && value != lastLyric) {
                lastLyric = value
                lyric.text = value
            }
        }

        @JavascriptInterface
        fun dismiss() = post { hidePanel() }

        @JavascriptInterface
        fun updatePlayState(isPlaying: Boolean) = post {
            if (isPlaying && panel?.isShowing == false && !showingSong) {
                showingSong = true
                entry!!.dismiss()
                showFloating()
            } else if (!isPlaying && showingSong) {
                showingSong = false
                song?.dismiss()
                showFloating()
            }
        }
    }

    fun close() {
        closed = true
        main.removeCallbacksAndMessages(null)
        client?.close()
        sensor?.unregisterListener(this)
        nativeData(Native.action("music", "cancelCover", "{}"))
        worker.shutdownNow()
        panel?.dismiss()
        entry?.dismiss()
        song?.dismiss()
        web?.apply {
            removeJavascriptInterface("JsBridge")
            removeJavascriptInterface(MusicHttpBridge.INTERFACE_NAME)
            stopLoading()
            destroy()
        }
        web = null
    }
}
