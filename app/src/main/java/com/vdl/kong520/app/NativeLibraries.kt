package com.vdl.kong520.app

import android.content.Context
import java.io.File
import java.nio.file.Files
import java.nio.file.StandardCopyOption
import java.util.zip.ZipFile

internal object NativeLibraries {
    @Volatile var moduleApk: String? = null

    /**
     * 找「模块 APK」的路径。
     *
     * 无尽纹理那套用 ModuleAssets 直接读模块 APK 里的 assets（kong.json、data 目录下的 json），
     * 它依赖 moduleApk 非空；ito 原本在 IXposedHookZygoteInit 里拿 parameters.modulePath。
     * TexInject 走 LibXposed，没有 zygote 阶段，所以这里从模块 classloader 的
     * findLibrary() 结果反推（返回 .../lib/arm64/libtexinject.so → .../base.apk）。
     */
    fun resolveModuleApk(): String {
        moduleApk?.let { return it }
        // 优先用 NativeCore 加载 so 时记下来的那个绝对路径（最可靠：就是模块 classloader 给的）。
        val candidates = ArrayList<String?>()
        try {
            candidates.add(com.kael.texinject.nativecore.NativeLibLoader.getLoadedLibPath())
        } catch (_: Throwable) {
        }
        // 兜底：从 /proc/self/maps 找已经映射进来的 libtexinject.so 路径。
        try {
            java.io.File("/proc/self/maps").forEachLine { line ->
                if (line.contains("libtexinject.so")) {
                    val idx = line.indexOf('/')
                    if (idx >= 0) candidates.add(line.substring(idx).trim())
                }
            }
        } catch (_: Throwable) {
        }
        try {
            val loader = NativeLibraries::class.java.classLoader
            if (loader != null) {
                val findLib = loader.javaClass.getDeclaredMethod("findLibrary", String::class.java)
                findLib.isAccessible = true
                candidates.add(findLib.invoke(loader, "texinject") as? String)
            }
        } catch (_: Throwable) {
        }
        try {
            val loader = com.kael.texinject.TexInjectHookInit::class.java.classLoader
            if (loader != null) {
                val findLib = loader.javaClass.getDeclaredMethod("findLibrary", String::class.java)
                findLib.isAccessible = true
                candidates.add(findLib.invoke(loader, "texinject") as? String)
            }
        } catch (_: Throwable) {
        }
        for (libPath in candidates) {
            if (libPath.isNullOrEmpty()) continue
            // 形式一：.../base.apk!/lib/arm64/libtexinject.so
            val bang = libPath.indexOf(".apk!")
            if (bang > 0) {
                val apk = File(libPath.substring(0, bang + 4))
                if (apk.isFile) { moduleApk = apk.absolutePath; return apk.absolutePath }
            }
            // 形式二：.../lib/arm64/libtexinject.so → .../base.apk
            var dir = File(libPath).parentFile
            while (dir != null && dir.name != "lib") dir = dir.parentFile
            dir?.parentFile?.let { root ->
                for (name in listOf("base.apk", "split_config.arm64_v8a.apk")) {
                    val apk = File(root, name)
                    if (apk.isFile) { moduleApk = apk.absolutePath; return apk.absolutePath }
                }
                root.listFiles()?.firstOrNull { it.name.endsWith(".apk") }?.let {
                    moduleApk = it.absolutePath
                    return it.absolutePath
                }
            }
        }
        return ""
    }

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
