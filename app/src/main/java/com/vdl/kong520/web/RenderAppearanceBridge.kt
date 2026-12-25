package com.vdl.kong520.web

import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.feature.FeatureRegistry
import org.json.JSONObject

internal object RenderAppearanceBridge {
    fun configureScale(name: String, percent: Double, failed: (String) -> Unit): Boolean = try {
        val result = FeatureRegistry.action("renderAppearance", "scale",
            JSONObject().put("name", name).put("percent", percent))
        FeatureRegistry.persist("renderAppearance", result.getJSONObject("settings"))
        true
    } catch (error: NativeFailure) {
        failed(requireNotNull(error.message))
        false
    }

    fun getScale(name: String, failed: (String) -> Unit): Int = try {
        FeatureRegistry.action("renderAppearance", "readScale", JSONObject().put("name", name))
            .getInt("percent")
    } catch (error: NativeFailure) {
        failed(requireNotNull(error.message))
        -1
    }

    fun configureStyle(effectName: String, color: String, glowPercent: Double, failed: (String) -> Unit): Boolean = try {
        val result = FeatureRegistry.action("renderAppearance", "style", JSONObject()
            .put("effect", effectName).put("color", color).put("glowPercent", glowPercent))
        FeatureRegistry.persist("renderAppearance", result.getJSONObject("settings"))
        true
    } catch (error: NativeFailure) {
        failed(requireNotNull(error.message))
        false
    }

    fun getStyle(effectName: String, failed: (String) -> Unit): String = try {
        FeatureRegistry.action("renderAppearance", "readStyle", JSONObject().put("effect", effectName)).toString()
    } catch (error: NativeFailure) {
        failed(requireNotNull(error.message))
        JSONObject().put("error", error.code).put("message", requireNotNull(error.message)).toString()
    }

    fun configureClient(settingsJson: String, failed: (String) -> Unit): Boolean = try {
        val result = FeatureRegistry.action("renderAppearance", "configureClient", JSONObject().put("settings", settingsJson))
        FeatureRegistry.persist("renderAppearance", result.getJSONObject("settings"))
        true
    } catch (error: NativeFailure) {
        failed(requireNotNull(error.message))
        false
    }

    fun getClientSettings(failed: (String) -> Unit): String = try {
        FeatureRegistry.query("renderAppearance", "clientSettings").toString()
    } catch (error: NativeFailure) {
        failed(requireNotNull(error.message))
        JSONObject().put("error", error.code).put("message", requireNotNull(error.message)).toString()
    }
}
