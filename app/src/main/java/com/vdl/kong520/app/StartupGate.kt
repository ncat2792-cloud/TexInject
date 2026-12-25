package com.vdl.kong520.app

import android.app.Activity
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeHost
import com.vdl.kong520.bridge.nativeData
import com.vdl.kong520.edition.Edition
import com.vdl.kong520.ui.ResourceAuthBootstrapActivity

internal object StartupGate {
    const val GAME_ACTIVITY = "com.mojang.minecraftpe.MainActivity"
    @Volatile private lateinit var gameLoader: ClassLoader
    @Volatile private var released = false

    fun beforeInstantiation(name: String, loader: ClassLoader): Activity? {
        if (name != GAME_ACTIVITY) return null
        gameLoader = loader
        if (released && authorized()) return null
        return ResourceAuthBootstrapActivity()
    }

    fun authorized() = NativeHost.initialized && Edition.isAuthorized()

    fun prepareOnWorker() {
        nativeData(Native.action("startup", "authorize", "{}"))
        Class.forName(GAME_ACTIVITY, true, gameLoader)
        nativeData(Native.action("startup", "prepare", "{}"))
    }

    fun release() {
        nativeData(Native.action("startup", "release", "{}"))
        released = true
    }

    fun revoke() {
        released = false
    }
}
