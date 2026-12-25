package com.vdl.kong520.bridge

import android.content.Context
import com.vdl.kong520.app.ModuleAssets
import com.vdl.kong520.settings.SettingsStore
import com.vdl.kong520.ui.ScriptOverlay
import org.json.JSONObject
import java.nio.ByteBuffer

/** Shared Android bridge callbacks for assets, settings, scripts, and chest storage. */
internal object NativePlatform {
    private lateinit var context: Context

    fun install(context: Context) {
        this.context = context.applicationContext
    }

    @JvmStatic
    fun activateScriptLabels(): Boolean = ScriptOverlay.activate()

    fun checkMidi(source: ByteBuffer): JSONObject {
        val output = arrayOfNulls<ByteBuffer>(1)
        return JSONObject(Native.actionBinary("formats", "parseMidi", "{}", source, output))
            .getJSONObject("data")
    }

    @JvmStatic
    fun readAsset(name: String): ByteArray = ModuleAssets.read(context, name) { it.readBytes() }

    @JvmStatic
    fun itemLanguageFiles(): String = ItemNameAssets.languageFiles(context).toString()

    @JvmStatic
    fun saveFeatureSettings(id: String, value: String) {
        SettingsStore.open(context).saveFeatureSettings(id, JSONObject(value))
    }

    private val chests by lazy { ChestStore(context, ChestStore.DATABASE) }

    @JvmStatic
    fun chestStorage(request: String): String {
        check(context.packageName == "com.netease.x19")
        val input = JSONObject(request)
        when (input.getString("action")) {
            "save" -> chests.save(input.getJSONArray("rows"))
            "search" -> return chests.search(input).toString()
            "setEnabled" -> SettingsStore.open(context).setChestMemory(input.getBoolean("enabled"))
            else -> error("未知箱子记忆存储操作")
        }
        return "{}"
    }
}
