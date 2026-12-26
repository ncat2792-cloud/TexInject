package com.vdl.kong520.bridge

import android.content.Context
import com.vdl.kong520.app.ModuleConfig
import com.vdl.kong520.app.NativeLibraries
import com.vdl.kong520.edition.Edition
import com.vdl.kong520.settings.SettingsStore
import org.json.JSONObject

/** Worker-thread library loading and Android facts, with native-owned business state. */
internal object NativeHost {
    @Volatile var initialized = false
        private set
    lateinit var config: ModuleConfig
        private set
    private var loaded = false

    @Synchronized
    fun load(context: Context) {
        if (loaded) return
        // 先确定模块 APK 路径，ModuleAssets 要从里面读 assets/kong.json。
        if (NativeLibraries.moduleApk == null) {
            val resolved = NativeLibraries.resolveModuleApk()
            android.util.Log.i("TexInject", "build: moduleApk = $resolved")
        }
        config = ModuleConfig.read(context)
        NativeLibraries.load(context, config.libraryName)
        loaded = true
    }

    @Synchronized
    fun initialize(context: Context): JSONObject {
        if (initialized) return nativeData(Native.query("core", "capabilities"))
        load(context)
        NativePlatform.install(context)
        val settings = SettingsStore.open(context)
        val arguments = Edition.initExtras(context, config)
            .put("dataDirectory", context.dataDir.absolutePath)
            .put("filesDirectory", context.filesDir.absolutePath)
            .put("cacheDirectory", context.cacheDir.absolutePath)
            .put("archiveDirectory", context.getExternalFilesDir(null)?.resolve("netease")?.absolutePath.orEmpty())
            .put("chestMemory", settings.chestMemory)
            .put("packExclusions", org.json.JSONArray(settings.packExclusions))
            .put("blockNetworkPacks", settings.blockNetworkPacks)
            .put("featureSettings", settings.allFeatureSettings())
        val capabilities = nativeData(Native.init(arguments.toString()))
        initialized = true
        return capabilities
    }

}
