package com.vdl.kong520.app

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import java.io.File
import java.io.InputStream
import java.nio.file.Files
import java.nio.file.StandardCopyOption
import java.util.zip.ZipFile

internal object ModuleAssets {
    fun <T> read(context: Context, path: String, consume: (InputStream) -> T): T {
        val name = path.removePrefix("assets/")
        var apk = NativeLibraries.moduleApk
        if (apk == null) {
            val resolved = NativeLibraries.resolveModuleApk()
            if (resolved.isNotEmpty()) apk = resolved
        }
        if (apk == null) {
            // 兜底：从模块自己的 ApplicationInfo 拿 sourceDir（模块是普通 APK，也能 createPackageContext）。
            try {
                val info = context.packageManager.getApplicationInfo("com.kael.texinject", 0)
                if (!info.sourceDir.isNullOrEmpty()) apk = info.sourceDir
            } catch (_: Throwable) {
            }
        }
        return if (apk == null) context.assets.open(name).use(consume)
        else ZipFile(apk).use { archive ->
            val entry = archive.getEntry("assets/$name") ?: error("模块 APK 缺少 $path")
            archive.getInputStream(entry).use(consume)
        }
    }

    fun bitmap(context: Context, path: String, width: Int, height: Int): Bitmap {
        val options = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        read(context, path) { BitmapFactory.decodeStream(it, null, options) }
        check(options.outWidth > 0 && options.outHeight > 0) { "无法解码登录页图片 $path" }
        var sample = 1
        while (options.outWidth / sample / 2 >= width && options.outHeight / sample / 2 >= height) sample *= 2
        options.inSampleSize = sample
        options.inJustDecodeBounds = false
        return read(context, path) { BitmapFactory.decodeStream(it, null, options) }
            ?: error("无法解码登录页图片 $path")
    }

    fun video(context: Context, path: String): File {
        val directory = File(context.filesDir, "storage/asset").apply { mkdirs() }
        val target = File(directory, path.substringAfterLast('/'))
        if (target.isFile && target.length() > 0) return target
        val temporary = File.createTempFile(".video-", ".part", directory)
        try {
            read(context, path) { input -> temporary.outputStream().use { input.copyTo(it) } }
            Files.move(temporary.toPath(), target.toPath(), StandardCopyOption.ATOMIC_MOVE,
                StandardCopyOption.REPLACE_EXISTING)
        } finally {
            temporary.delete()
        }
        return target
    }
}
