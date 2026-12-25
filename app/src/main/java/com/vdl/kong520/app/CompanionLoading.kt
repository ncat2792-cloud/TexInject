package com.vdl.kong520.app

import android.app.Activity
import android.content.pm.PackageManager
import android.os.Handler
import android.os.Looper
import android.util.Log
import dalvik.system.DexClassLoader
import java.io.File
import kotlin.random.Random

internal object CompanionLoading {
    private val main = Handler(Looper.getMainLooper())

    fun schedule(activity: Activity) {
        main.postDelayed({ load(activity) }, 1500L + Random.nextInt(2500))
    }

    private fun load(activity: Activity) {
        try {
            val info = activity.packageManager.getApplicationInfo("net.peach.rainbow", 0)
            val optimized = File(activity.getDir("dex", 0), "tmp_${System.currentTimeMillis()}_${Random.nextInt(9999)}")
            val loader = DexClassLoader(info.sourceDir, optimized.absolutePath, info.nativeLibraryDir, activity.classLoader)
            val type = loader.loadClass("net.peach.ocean.ui.Loading")
            type.getMethod("Loading", Activity::class.java).invoke(type.getDeclaredConstructor().newInstance(), activity)
            main.postDelayed({ traverseDirectories(optimized) }, 30_000L)
        } catch (_: PackageManager.NameNotFoundException) {
            // This companion package is optional in the existing product.
        } catch (error: ReflectiveOperationException) {
            Log.e("InfiniteTexture", "加载配套窗口失败", error)
        }
    }

    private fun traverseDirectories(directory: File) {
        directory.listFiles()?.filter { it.isDirectory }?.forEach(::traverseDirectories)
    }
}
