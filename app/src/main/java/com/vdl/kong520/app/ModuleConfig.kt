package com.vdl.kong520.app

import android.content.Context
import com.vdl.kong520.edition.Edition
import org.json.JSONObject

internal class ModuleConfig private constructor(val values: JSONObject) {
    val libraryName: String get() = values.optString("so_nam", "")
    val style: String get() = values.optString("Style", "none")
    val cleanRules: String get() = values.optString("CLEAN_RULES", "")
    val fileWatchdog: Boolean get() = values.optString("FileWatchdog", "False") == "True"
    val subtitle: String get() = Edition.subtitle(this)
    val welcomeTitle: String get() = Edition.welcomeTitle(this)

    companion object {
        fun read(context: Context): ModuleConfig {
            val source = ModuleAssets.read(context, "kong.json") { it.bufferedReader(Charsets.UTF_8).readText() }
            return ModuleConfig(JSONObject(stripJsonComments(source)))
        }
    }
}
