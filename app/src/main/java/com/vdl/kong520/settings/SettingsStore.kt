package com.vdl.kong520.settings

import android.content.Context
import android.content.SharedPreferences
import org.json.JSONObject
import java.io.IOException

internal class SettingsStore private constructor(private val storage: SharedPreferences, initial: JSONObject) {
    data class Login(val remembered: Boolean, val card: String)
    data class Atlas(val mode: String, val markers: Boolean, val avatar: Boolean, val fadeMinutes: Int, val minimap: Boolean = true)
    data class ChestPager(val all: Boolean, val cross: Boolean)
    data class OverlayPos(val x: Int, val y: Int)

    @Volatile private var settings = initial

    val login: Login get() {
        val snapshot = settings
        val remembered = snapshot.getBoolean("autoLogin")
        return Login(remembered, if (remembered) snapshot.getString("savedCard") else "")
    }

    val appearance get() = settings.getString("appearance")
    val scriptQuickWindow get() = settings.getBoolean("scriptQuickWindow")
    val chestMemory get() = settings.getBoolean("chestMemory")
    val projectionMaterialOverlay get() = settings.optBoolean("projectionMaterialOverlay", false)
    val projectionPrinterOverlay get() = settings.optBoolean("projectionPrinterOverlay", false)
    val featureList get() = settings.optBoolean("featureList", true)
    val pixelArtWidth get() = settings.optInt("pixelArtWidth", 64).coerceIn(1, 512)
    val pixelArtRotateX get() = normalizeQuarterAngle(settings.optInt("pixelArtRotateX", 0))
    val pixelArtRotateY get() = normalizeQuarterAngle(settings.optInt("pixelArtRotateY", 0))
    val pixelArtAutoMaps get() = settings.optBoolean("pixelArtAutoMaps", false)
    val pixelArtBlocksPerSecond get() = settings.optInt("pixelArtBlocksPerSecond", 20)
    val blockNetworkPacks get() = settings.optBoolean("blockNetworkPacks", false)
    val packExclusions: List<String> get() {
        val array = settings.optJSONArray("packExclusions") ?: return emptyList()
        return List(array.length()) { index -> array.optString(index) }.filter(String::isNotEmpty)
    }
    val packExclusionMeta: JSONObject get() {
        val raw = settings.optJSONObject("packExclusionMeta") ?: return JSONObject()
        return JSONObject(raw.toString())
    }
    fun savePackExclusions(keys: Collection<String>, blockNetwork: Boolean, meta: JSONObject) = update {
        val array = org.json.JSONArray()
        keys.distinct().forEach { array.put(it) }
        put("packExclusions", array)
        put("blockNetworkPacks", blockNetwork)
        put("packExclusionMeta", JSONObject(meta.toString()))
    }
    fun overlayPosition(key: String, defaultX: Int, defaultY: Int): OverlayPos {
        val obj = settings.optJSONObject("overlayPos")?.optJSONObject(key)
        return OverlayPos(obj?.optInt("x", defaultX) ?: defaultX, obj?.optInt("y", defaultY) ?: defaultY)
    }
    fun saveOverlayPosition(key: String, x: Int, y: Int) = update {
        val map = optJSONObject("overlayPos") ?: JSONObject().also { put("overlayPos", it) }
        map.put(key, JSONObject().put("x", x).put("y", y))
    }
    fun setProjectionMaterialOverlay(enabled: Boolean) = update { put("projectionMaterialOverlay", enabled) }
    fun setProjectionPrinterOverlay(enabled: Boolean) = update { put("projectionPrinterOverlay", enabled) }
    fun setFeatureList(enabled: Boolean) = update { put("featureList", enabled) }
    fun setPixelArtWidth(width: Int) = update { put("pixelArtWidth", width.coerceIn(1, 512)) }
    fun setPixelArtRotation(rotateX: Int, rotateY: Int) = update {
        put("pixelArtRotateX", normalizeQuarterAngle(rotateX))
        put("pixelArtRotateY", normalizeQuarterAngle(rotateY))
    }
    fun setPixelArtAutoMaps(enabled: Boolean) = update { put("pixelArtAutoMaps", enabled) }
    fun setPixelArtBlocksPerSecond(rate: Int) {
        require(rate in 1..200000) { "像素画导入速度超出范围: $rate" }
        update { put("pixelArtBlocksPerSecond", rate) }
    }
    private fun normalizeQuarterAngle(angle: Int): Int = if (angle == 90 || angle == 180 || angle == 270) angle else 0
    fun featureSettings(id: String): JSONObject {
        val value = settings.getJSONObject("features").optJSONObject(id) ?: return JSONObject()
        return JSONObject(value.toString())
    }

    fun allFeatureSettings(): JSONObject = JSONObject(settings.getJSONObject("features").toString())

    @Synchronized
    fun saveFeatureSettings(id: String, value: JSONObject) {
        val next = JSONObject(settings.toString())
        next.getJSONObject("features").put(id, JSONObject(value.toString()))
        if (!storage.edit().putString(SNAPSHOT, next.toString()).commit()) throw IOException("无法保存功能偏好")
        settings = next
    }
    val chestPager: ChestPager get() {
        val snapshot = settings
        return ChestPager(snapshot.getBoolean("chestPagerAll"), snapshot.getBoolean("chestPagerCross"))
    }

    val atlas: Atlas get() {
        val snapshot = settings
        return Atlas(snapshot.getString("atlasMode"), snapshot.getBoolean("atlasMarkers"),
            snapshot.getBoolean("atlasAvatar"), snapshot.getInt("atlasFadeMinutes"),
            snapshot.optBoolean("atlasMinimap", true))
    }

    fun saveLogin(card: String, remembered: Boolean) = update {
        put("autoLogin", remembered)
        put("savedCard", if (remembered) card else "")
    }

    fun saveAtlas(atlas: Atlas) = update {
        put("atlasMode", atlas.mode)
        put("atlasMarkers", atlas.markers)
        put("atlasAvatar", atlas.avatar)
        put("atlasFadeMinutes", atlas.fadeMinutes)
        put("atlasMinimap", atlas.minimap)
    }

    fun setAppearance(mode: String) = update { put("appearance", mode) }
    fun setScriptQuickWindow(enabled: Boolean) = update { put("scriptQuickWindow", enabled) }
    fun setChestMemory(enabled: Boolean) = update { put("chestMemory", enabled) }
    fun saveChestPager(value: ChestPager) = update {
        put("chestPagerAll", value.all)
        put("chestPagerCross", value.cross)
    }

    @Synchronized
    private fun update(change: JSONObject.() -> Unit) {
        val next = JSONObject(settings.toString()).apply(change)
        storage.edit().putString(SNAPSHOT, next.toString()).apply()
        settings = next
    }

    companion object {
        private const val SNAPSHOT = "settings"
        private var instance: SettingsStore? = null

        @Synchronized
        fun open(context: Context): SettingsStore {
            instance?.let { return it }
            val app = context.applicationContext
            val storage = app.getSharedPreferences("infinitecz_settings_v1", Context.MODE_PRIVATE)
            val saved = storage.getString(SNAPSHOT, null)
            val snapshot = if (saved == null) {
                migrate(app).also { storage.edit().putString(SNAPSHOT, it.toString()).apply() }
            } else JSONObject(saved)
            if (!snapshot.has("buildingLegacy")) snapshot.put("buildingLegacy", projection(app))
            val features = if (snapshot.has("features")) snapshot.getJSONObject("features") else JSONObject()
            if (!features.has("building")) features.put("building", snapshot.getJSONObject("buildingLegacy"))
            snapshot.put("features", features)
            val pager = app.getSharedPreferences("chest_pager", Context.MODE_PRIVATE)
            if (!snapshot.has("chestPagerAll")) snapshot.put("chestPagerAll", pager.getBoolean("sort_all", false))
            if (!snapshot.has("chestPagerCross")) {
                val mode = requireNotNull(pager.getString("sort_mode", "per_chest"))
                require(mode == "per_chest" || mode == "cross_chest") { "分页箱子整理模式无效" }
                snapshot.put("chestPagerCross", mode == "cross_chest")
            }
            storage.edit().putString(SNAPSHOT, snapshot.toString()).apply()
            return SettingsStore(storage, snapshot).also { instance = it }
        }

        private fun migrate(context: Context): JSONObject {
            val auth = context.getSharedPreferences("auth_prefs", Context.MODE_PRIVATE)
            val appearance = context.getSharedPreferences("infinitecz_appearance", Context.MODE_PRIVATE)
            val scripts = context.getSharedPreferences("infinitecz_script_ui", Context.MODE_PRIVATE)
            val chest = context.getSharedPreferences("infinitecz_chest_memory", Context.MODE_PRIVATE)
            val atlas = context.getSharedPreferences("memory_atlas_ui_v1", Context.MODE_PRIVATE)
            val remembered = auth.getBoolean("auto_login", true)
            return JSONObject()
                .put("autoLogin", remembered)
                .put("savedCard", if (remembered) auth.getString("saved_qqid", "").orEmpty() else "")
                .put("appearance", appearance.getString("mode", "LIGHT") ?: "LIGHT")
                .put("scriptQuickWindow", scripts.getBoolean("quick_window", false))
                .put("chestMemory", chest.getBoolean("enabled", true))
                .put("atlasMode", atlas.getString("mode", "RELIEF") ?: "RELIEF")
                .put("atlasMarkers", atlas.getBoolean("markers", true))
                .put("atlasAvatar", atlas.getBoolean("avatar", true))
                .put("atlasFadeMinutes", atlas.getInt("fadeMinutes", 80))
                .put("atlasMinimap", atlas.getBoolean("minimap", true))
        }

        private fun projection(context: Context): JSONObject {
            val preferences = context.getSharedPreferences("build_projection_ui", Context.MODE_PRIVATE)
            return JSONObject().put("legacy", JSONObject(preferences.all))
        }
    }
}
