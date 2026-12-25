package com.vdl.kong520.ui

import android.app.Activity
import android.app.Application
import android.app.Dialog
import android.graphics.Color
import android.graphics.drawable.ColorDrawable
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.ViewGroup
import android.view.WindowManager
import com.vdl.kong520.app.StartupGate
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.NativeHost
import com.vdl.kong520.bridge.nativeData

/** Overlays the real game MainActivity with the Kraft launcher until hall entry or official SDK yield. */
internal class GameStartupProgressOverlay private constructor(
    private val app: Application,
    private val meta: Meta
) : Application.ActivityLifecycleCallbacks {
    data class Meta(
        val modVersion: String,
        val gameVersion: String,
        val notice: String = "",
        val branchCount: Int = 0
    )
    private val main = Handler(Looper.getMainLooper())
    private var game: Activity? = null
    private var dialog: Dialog? = null
    private var view: GameStartupLauncherView? = null
    private var lastSnapshot: GameStartupSnapshot? = null
    private var lastProgressAt = 0L
    private var yieldedToOfficialSdk = false
    private val attachTimeout = Runnable(::stop)
    private val poll = Runnable(::readState)
    private val showOriginal: () -> Unit = {
        StartupLogStore.record("用户手动切换至原版界面")
        stop()
    }

    private fun readState() {
        val activity = game ?: return
        if (activity.isFinishing || activity.isDestroyed) {
            stop()
            return
        }
        StartupLogStore.ingestNativeLogs()
        val now = SystemClock.uptimeMillis()
        val snapshot = querySnapshot()
        if (snapshot == null) {
            stop()
            return
        }
        if (snapshot.shouldDismissPermanently) {
            StartupLogStore.record(
                if (snapshot.enteredHall) "已观察到游戏大厅，启动台自动切入游戏"
                else "宿主进入原版阶段，启动台自动交还画面"
            )
            stop()
            return
        }
        if (snapshot != lastSnapshot || snapshot.officialUiVisible || yieldedToOfficialSdk) {
            lastSnapshot = snapshot
            lastProgressAt = now
        } else if (now - lastProgressAt >= STALL_TIMEOUT_MS) {
            StartupLogStore.record("启动状态长时间未推进，自动交还原版界面", error = true)
            stop()
            return
        }

        if (snapshot.officialUiVisible || yieldedToOfficialSdk) {
            dismissWindow()
        } else {
            if (dialog == null && !open(activity)) {
                stop()
                return
            }
            view?.renderHostSnapshot(snapshot, showOriginal)
        }
        main.postDelayed(poll, POLL_INTERVAL_MS)
    }

    private fun querySnapshot(): GameStartupSnapshot? {
        if (!NativeHost.initialized) return null
        return try {
            GameStartupSnapshot.from(nativeData(Native.query("startup", "progress")))
        } catch (_: NativeFailure) {
            null
        }
    }

    private fun open(activity: Activity): Boolean {
        val content = GameStartupLauncherView(activity).apply {
            setWelcomeTitle(NativeHost.config.welcomeTitle)
            applyTakeoverMetadata(meta.modVersion, meta.gameVersion, meta.notice, meta.branchCount)
        }
        val overlay = Dialog(activity, android.R.style.Theme_DeviceDefault_NoActionBar_Fullscreen).apply {
            setContentView(content)
            setCanceledOnTouchOutside(false)
            setOnCancelListener { stop() }
            window?.setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
        }
        try {
            overlay.show()
        } catch (_: WindowManager.BadTokenException) {
            return false
        }
        overlay.window?.let { window ->
            window.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
            KraftKit.applyFullscreenWindow(window)
        }
        view = content
        dialog = overlay
        return true
    }

    private fun closeWindow() {
        main.removeCallbacks(poll)
        dismissWindow()
        lastSnapshot = null
    }

    private fun dismissWindow() {
        val active = dialog
        dialog = null
        view = null
        if (active == null) return
        active.window?.decorView?.let {
            if (active.isShowing) {
                try { active.dismiss() }
                catch (_: IllegalArgumentException) {}
            }
        }
    }

    private fun stop() {
        main.removeCallbacks(attachTimeout)
        closeWindow()
        game = null
        app.unregisterActivityLifecycleCallbacks(this)
    }

    override fun onActivityCreated(activity: Activity, savedInstanceState: Bundle?) {
        if (activity.javaClass.name == StartupGate.GAME_ACTIVITY) game = activity
    }

    override fun onActivityResumed(activity: Activity) {
        if (activity === game) {
            yieldedToOfficialSdk = false
            lastProgressAt = SystemClock.uptimeMillis()
            main.removeCallbacks(attachTimeout)
            readState()
        } else if (isOfficialSdkActivity(activity)) {
            yieldedToOfficialSdk = true
            StartupLogStore.record("检测到官方账号/网页窗口（${activity.javaClass.simpleName}），暂让启动台")
            dismissWindow()
        }
    }

    override fun onActivityPaused(activity: Activity) {
        if (activity === game) closeWindow()
    }

    override fun onActivityDestroyed(activity: Activity) {
        if (activity === game) stop()
    }

    override fun onActivityStarted(activity: Activity) = Unit
    override fun onActivityStopped(activity: Activity) = Unit
    override fun onActivitySaveInstanceState(activity: Activity, outState: Bundle) = Unit

    private fun isOfficialSdkActivity(activity: Activity): Boolean {
        val name = activity.javaClass.name
        return name.contains("mpay", ignoreCase = true) ||
            name.contains("NgWebview", ignoreCase = true) ||
            name.contains("unisdk", ignoreCase = true) ||
            name.contains("LoginActivity", ignoreCase = true)
    }

    companion object {
        private const val POLL_INTERVAL_MS = 300L
        private const val STALL_TIMEOUT_MS = 120_000L
        private const val ATTACH_TIMEOUT_MS = 20_000L

        fun arm(app: Application, meta: Meta) {
            if (!NativeHost.initialized) return
            val snapshot = try {
                GameStartupSnapshot.from(nativeData(Native.query("startup", "progress")))
            } catch (_: NativeFailure) {
                null
            } ?: return
            if (snapshot.shouldDismissPermanently) return
            val overlay = GameStartupProgressOverlay(app, meta)
            app.registerActivityLifecycleCallbacks(overlay)
            overlay.main.postDelayed(overlay.attachTimeout, ATTACH_TIMEOUT_MS)
        }
    }
}
