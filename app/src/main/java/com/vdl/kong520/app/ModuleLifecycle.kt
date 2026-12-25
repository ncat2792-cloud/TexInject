package com.vdl.kong520.app

import android.app.Activity
import android.app.Application
import android.os.Bundle
import com.vdl.kong520.edition.Edition
import com.vdl.kong520.ui.FpsOverlay
import com.vdl.kong520.ui.MusicOverlay
import com.vdl.kong520.web.WebPanel
import java.util.Collections
import java.util.WeakHashMap

internal object ModuleLifecycle : Application.ActivityLifecycleCallbacks {
    private val registeredApps = Collections.newSetFromMap(WeakHashMap<Application, Boolean>())
    var activity: Activity? = null
        private set
    private var fps: FpsOverlay? = null
    private var web: WebPanel? = null
    private var music: MusicOverlay? = null

    fun register(application: Application) {
        if (!registeredApps.add(application)) return
        application.registerActivityLifecycleCallbacks(this)
    }

    override fun onActivityCreated(activity: Activity, state: Bundle?) {
        if (activity.javaClass.name != StartupGate.GAME_ACTIVITY) return
        if (!StartupGate.authorized()) return
        if (this.activity === activity) return
        register(activity.application)
        fps?.close()
        web?.close()
        music?.close()
        this.activity?.let(Edition::unbindPushActivity)
        this.activity = activity
        val frameDisplay = FpsOverlay(activity)
        fps = frameDisplay
        web = WebPanel(activity, frameDisplay).also { it.start() }
        music = MusicOverlay(activity).also { it.start() }
        Edition.bindPushActivity(activity)
        ProcessServices.start(activity)
        CompanionLoading.schedule(activity)
    }

    override fun onActivityDestroyed(activity: Activity) {
        if (this.activity !== activity) return
        authorizationLost()
        Edition.unbindPushActivity(activity)
        this.activity = null
    }

    fun refreshHud() { web?.refreshHud() }

    fun authorizationLost() {
        fps?.close()
        fps = null
        web?.close()
        web = null
        music?.close()
        music = null
    }

    override fun onActivityStarted(activity: Activity) {}
    override fun onActivityResumed(activity: Activity) { if (this.activity === activity) web?.resume() }
    override fun onActivityPaused(activity: Activity) { if (this.activity === activity) web?.pause() }
    override fun onActivityStopped(activity: Activity) {}
    override fun onActivitySaveInstanceState(activity: Activity, state: Bundle) {}
}
