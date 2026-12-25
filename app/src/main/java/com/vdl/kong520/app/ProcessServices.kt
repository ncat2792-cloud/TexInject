package com.vdl.kong520.app

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.util.Log
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.nativeData
import com.vdl.kong520.edition.Edition
import com.vdl.kong520.ui.FishingNotifications
import com.vdl.kong520.ui.KraftToast
import com.vdl.kong520.resources.ResourceCleanup
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit

internal object ProcessServices {
    private val worker = Executors.newSingleThreadScheduledExecutor()
    private val main = Handler(Looper.getMainLooper())
    private var started = false

    fun start(context: Context) {
        if (started) return
        started = true
        worker.execute {
            try {
                ResourceCleanup.configure(context.applicationContext)
                Edition.startPushService()
                worker.scheduleWithFixedDelay(::poll, 0, 250, TimeUnit.MILLISECONDS)
            } catch (error: NativeFailure) {
                main.post { started = false }
                Log.e("InfiniteTexture", "后台服务启动失败", error)
            }
        }
    }

    private fun saveChests() {
        try {
            nativeData(Native.action("chestMemory", "save", "{}"))
        } catch (error: NativeFailure) {
            val message = requireNotNull(error.message)
            main.post { ModuleLifecycle.activity?.let { KraftToast.show(it, message, KraftToast.LONG_MS) } }
        }
    }

    private fun poll() {
        try {
            val authorized = Edition.isAuthorized()
            if (!authorized) ResourceCleanup.stop()
            else saveChests()
            val events = Edition.pollPushEvents()
            val scriptBatch = nativeData(Native.query("scripts", "events"))
            val scripts = scriptBatch.getJSONArray("events")
            val fishing = if (authorized) FishingNotifications.read(
                nativeData(Native.action("autoFishing", "takeNotifications", "{}"))
            ) else null
            main.post {
                if (!authorized) {
                    StartupGate.revoke()
                    Edition.clearPush()
                    ModuleLifecycle.authorizationLost()
                }
                else {
                    if (scriptBatch.getBoolean("hudChanged")) ModuleLifecycle.refreshHud()
                    val target = ModuleLifecycle.activity
                    if (fishing != null && target != null) KraftToast.show(target, fishing.message, fishing.durationMs)
                    repeat(events.length()) { Edition.presentPushEvent(events.getJSONObject(it)) }
                    repeat(scripts.length()) {
                        val event = scripts.getJSONObject(it)
                        val duration = if (event.getInt("duration") > 2000) KraftToast.LONG_MS else KraftToast.SHORT_MS
                        if (target != null) KraftToast.show(target, event.getString("message"), duration)
                    }
                }
            }
        } catch (error: NativeFailure) {
            Log.e("InfiniteTexture", "推送事件读取失败", error)
        }
    }
}
