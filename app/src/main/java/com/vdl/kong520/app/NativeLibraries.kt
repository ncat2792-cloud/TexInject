package com.vdl.kong520.app

import android.content.Context
import java.io.File
import java.nio.file.Files
import java.nio.file.StandardCopyOption
import java.util.zip.ZipFile

internal object NativeLibraries {
    @Volatile var moduleApk: String? = null

    @Synchronized
    fun prepare(context: Context, vararg names: String): File {
        val source = moduleApk ?: return File(context.applicationInfo.nativeLibraryDir)
        val apk = File(source)
        val directory = File(context.codeCacheDir,
            "infinite_texture/${apk.length()}-${apk.lastModified()}").apply { mkdirs() }
        ZipFile(apk).use { archive ->
            for (name in names) {
                val library = File(directory, "lib$name.so")
                if (library.isFile) continue
                val entry = archive.getEntry("lib/arm64-v8a/${library.name}")
                    ?: error("模块 APK 缺少 ${library.name}")
                val temporary = File.createTempFile(".native-", ".so", directory)
                try {
                    archive.getInputStream(entry).use { input ->
                        temporary.outputStream().use { input.copyTo(it) }
                    }
                    temporary.setExecutable(true, true)
                    Files.move(temporary.toPath(), library.toPath(), StandardCopyOption.ATOMIC_MOVE,
                        StandardCopyOption.REPLACE_EXISTING)
                } finally {
                    temporary.delete()
                }
            }
        }
        return directory
    }

    fun load(context: Context, name: String) {
        // TexInject 的 so 已经由 NativeLibLoader 从「模块 classloader」载入了，
        // 这里直接复用；否则 System.loadLibrary 会去游戏的 nativeLibraryDir 找，找不到。
        try {
            if (com.kael.texinject.nativecore.NativeCore.isNativeReady()) return
        } catch (_: Throwable) {
        }
        if (moduleApk == null) System.loadLibrary(name)
        else System.load(File(prepare(context, name), "lib$name.so").absolutePath)
    }
}
