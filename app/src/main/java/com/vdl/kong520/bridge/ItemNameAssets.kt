package com.vdl.kong520.bridge

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject
import java.util.zip.ZipFile

internal object ItemNameAssets {
    fun languageFiles(context: Context): JSONArray {
        val paths = linkedSetOf(context.applicationInfo.sourceDir)
        context.applicationInfo.splitSourceDirs?.forEach(paths::add)
        val files = JSONArray()
        for (pack in listOf("vanilla", "vanilla_netease")) {
            for (path in paths) ZipFile(path).use { archive ->
                val entry = archive.getEntry("assets/assets/resource_packs/$pack/texts/zh_CN.lang")
                    ?: archive.getEntry("assets/resource_packs/$pack/texts/zh_CN.lang")
                if (entry != null) {
                    val text = archive.getInputStream(entry).bufferedReader(Charsets.UTF_8).use { it.readText() }
                    files.put(JSONObject().put("overlay", pack == "vanilla_netease").put("text", text))
                }
            }
        }
        return files
    }
}
