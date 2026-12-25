package com.vdl.kong520.app

import android.content.Context
import android.util.Log
import java.io.IOException
import java.io.File
import java.lang.reflect.Field
import xcrash.XCrash

internal object CrashCollector {
    private var initialized = false
    @Volatile private var handler: Thread.UncaughtExceptionHandler? = null
    private lateinit var delegate: Field

    @Synchronized
    fun initialize(context: Context) {
        if (initialized) return
        try {
            val directory = NativeLibraries.prepare(context, "xcrash", "xcrash_dumper")
            val logs = File(context.externalMediaDirs.firstOrNull() ?: context.filesDir, "crash_logs")
            val result = XCrash.init(context, XCrash.InitParameters()
                .setLogDir(logs.absolutePath)
                .setNativeLibDir(directory.absolutePath)
                .setLibLoader { name -> NativeLibraries.load(context, name) })
            val current = Thread.getDefaultUncaughtExceptionHandler()
            if (current?.javaClass?.name == "xcrash.JavaCrashHandler") {
                delegate = current.javaClass.getDeclaredField("defaultHandler").apply { isAccessible = true }
                handler = current
            }
            initialized = result == 0
            if (result != 0) Log.e("InfiniteTexture", "xCrash 初始化返回 $result")
        } catch (error: IOException) {
            Log.e("InfiniteTexture", "xCrash 初始化失败", error)
        } catch (error: ReflectiveOperationException) {
            Log.e("InfiniteTexture", "xCrash 初始化失败", error)
        } catch (error: UnsatisfiedLinkError) {
            Log.e("InfiniteTexture", "xCrash 初始化失败", error)
        } catch (error: SecurityException) {
            Log.e("InfiniteTexture", "xCrash 初始化失败", error)
        }
    }

    fun continueWith(requested: Thread.UncaughtExceptionHandler?): Thread.UncaughtExceptionHandler? {
        val collector = handler ?: return requested
        if (requested === collector || requested == null) return requested
        delegate.set(collector, requested)
        return collector
    }
}
