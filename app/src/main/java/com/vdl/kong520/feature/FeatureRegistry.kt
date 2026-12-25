package com.vdl.kong520.feature

import org.json.JSONArray
import org.json.JSONObject
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativePlatform
import com.vdl.kong520.bridge.nativeData

internal data class FeatureDescriptor(
    val id: String,
    val title: String,
    val category: String,
    val toggle: Boolean,
    val settings: JSONArray,
    val settingsPersistedByFeature: Boolean
)

internal data class FeatureToggleState(
    val id: String,
    val title: String,
    val enabled: Boolean
)

internal object FeatureRegistry {
    fun descriptors(): List<FeatureDescriptor> {
        val rows = nativeData(Native.query("features", "descriptors")).getJSONArray("features")
        return List(rows.length()) { index ->
            val row = rows.getJSONObject(index)
            FeatureDescriptor(row.getString("id"), row.getString("title"), row.getString("category"),
                row.getBoolean("toggle"), row.getJSONArray("settings"), row.getBoolean("settingsPersistedByFeature"))
        }
    }

    fun enabledStates(): List<FeatureToggleState> {
        val rows = nativeData(Native.query("features", "enabled")).getJSONArray("features")
        return List(rows.length()) { index ->
            val row = rows.getJSONObject(index)
            FeatureToggleState(row.getString("id"), row.getString("title"), row.getBoolean("enabled"))
        }
    }

    fun query(id: String, name: String = "status") = nativeData(Native.query(id, name))

    fun action(id: String, name: String, args: JSONObject = JSONObject()) =
        nativeData(Native.action(id, name, args.toString()))

    fun actionBinary(id: String, name: String, args: JSONObject = JSONObject()): Pair<JSONObject, java.nio.ByteBuffer> {
        val output = arrayOfNulls<java.nio.ByteBuffer>(1)
        val data = nativeData(Native.actionBinary(id, name, args.toString(), EMPTY_BUFFER, output))
        return data to checkNotNull(output[0])
    }

    private val EMPTY_BUFFER: java.nio.ByteBuffer = java.nio.ByteBuffer.allocateDirect(0)

    fun toggle(id: String) = action(id, "toggle")

    fun persist(id: String, args: JSONObject) {
        NativePlatform.saveFeatureSettings(id, args.toString())
    }

    fun configure(id: String, args: JSONObject, persistInSettingsStore: Boolean = true): JSONObject {
        val result = action(id, "configure", args)
        if (persistInSettingsStore && (!result.has("accepted") || result.getBoolean("accepted"))) {
            NativePlatform.saveFeatureSettings(id, args.toString())
        }
        return result
    }
}

