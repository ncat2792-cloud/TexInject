package com.vdl.kong520.web

import android.os.Handler
import android.os.Looper
import android.webkit.JavascriptInterface
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.nativeData
import com.vdl.kong520.bridge.ChestStore
import com.vdl.kong520.edition.Edition
import com.vdl.kong520.feature.FeatureRegistry
import com.vdl.kong520.ui.CrosshairOverlay
import com.vdl.kong520.ui.FpsOverlay
import com.vdl.kong520.ui.MemoryAtlas
import com.vdl.kong520.ui.ResourcePanel
import com.vdl.kong520.ui.ScriptsPanel
import com.vdl.kong520.ui.ShulkerOverlay
import com.vdl.kong520.ui.SoundCompassOverlay
import com.vdl.kong520.ui.SoundSubtitlesOverlay
import org.json.JSONArray
import org.json.JSONObject

/** Keep each migrated WebView method's original JavaScript signature here. */
internal class JsBridge(
    private val fps: FpsOverlay,
    private val resources: ResourcePanel,
    private val scripts: ScriptsPanel,
    private val showChecklist: () -> Unit,
    private val showChests: () -> Unit,
    private val showChestPager: () -> Unit,
    private val atlas: MemoryAtlas,
    private val crosshair: CrosshairOverlay,
    private val shulker: ShulkerOverlay,
    private val soundSubtitles: SoundSubtitlesOverlay,
    private val soundCompass: SoundCompassOverlay,
    private val containers: () -> SubContainers?,
    private val onFailure: (String) -> Unit,
    private val showBuilding: (String) -> Unit, private val toggleFreeCamOverlay: () -> Unit,
    private val policy: WebPolicy? = null
) {
    private val main = Handler(Looper.getMainLooper())
    private var attached = true

    @JavascriptInterface
    fun FPSdisplay() {
        post {
            try {
                FeatureRegistry.toggle("fps")
                fps.toggle()
            } catch (error: NativeFailure) {
                onFailure(error.message ?: "帧率显示失败")
            }
        }
    }

    @JavascriptInterface
    fun loadMaterial() = post { resources.loadMaterial() }

    @JavascriptInterface
    fun extractMaterial() = post { resources.extractMaterial() }

    @JavascriptInterface
    fun deleteEN() = post { resources.deleteEN() }

    @JavascriptInterface
    fun selectBranch() = post { Edition.selectBranch(resources) }

    @JavascriptInterface
    fun openResourcePackManager() = post { resources.openResourcePackManager() }

    @JavascriptInterface
    fun reloadResourcePacks() = post { resources.reloadResourcePacks() }

    @JavascriptInterface
    fun openLocalScriptPanel() = post { scripts.show() }

    @JavascriptInterface
    fun openCraftingChecklist() = post(showChecklist)

    @JavascriptInterface
    fun openChestMemory() = post(showChests)

    @JavascriptInterface
    fun openChestPager() = post(showChestPager)

    @JavascriptInterface
    fun configureProjectionPrinterRate(rate: Int): Boolean = try {
        FeatureRegistry.action("building", "configure", JSONObject().put("blocksPerSecond", rate))
        true
    } catch (error: NativeFailure) {
        post { onFailure(error.message ?: "施工速度配置失败") }
        false
    }

    @JavascriptInterface
    fun getProjectionPrinterRate(): Int = FeatureRegistry.query("building").optInt("blocksPerSecond", 20)

    @JavascriptInterface
    fun openBuildingTools() = post { showBuilding("tools") }

    @JavascriptInterface
    fun openBuildImport() = post { showBuilding("import") }

    @JavascriptInterface
    fun openBuildExport() = post { showBuilding("export") }

    @JavascriptInterface
    fun openBuildProjection() = post { showBuilding("projection") }

    @JavascriptInterface
    fun openPixelArtImport() = post { showBuilding("pixelArt") }

    @JavascriptInterface
    fun toggleChestPager() {
        FeatureRegistry.toggle("chestPager")
    }

    @JavascriptInterface
    fun toggleChestMemory() {
        FeatureRegistry.toggle("chestMemory")
    }

    @JavascriptInterface
    fun requestChestMemoryPage(query: String, offset: Int, limit: Int): String =
        gameQuery("requestChestMemoryPage", query, offset, limit)

    @JavascriptInterface
    fun toggleCrosshairBlockInfo() = post(crosshair::toggle)

    @JavascriptInterface
    fun getCrosshairTarget(): String = FeatureRegistry.query("crosshairBlockInfo", "target").toString()

    @JavascriptInterface
    fun toggleChunkGrid() {
        try {
            FeatureRegistry.toggle("chunkGrid")
        } catch (error: NativeFailure) {
            post { onFailure(error.message!!) }
        }
    }

    @JavascriptInterface
    fun getCameraPresentationState(): String =
        nativeData(Native.query("game", "cameraPresentation")).toString()

    @JavascriptInterface
    fun getChunkGridMode(): String = FeatureRegistry.query("chunkGrid", "status").getString("mode")

    @JavascriptInterface
    fun configureChunkGridMode(mode: String): Boolean {
        val args = JSONObject().put("mode", mode)
        return FeatureRegistry.configure("chunkGrid", args).getBoolean("accepted")
    }

    @JavascriptInterface
    fun toggleShulkerPreview() = post(shulker::toggle)

    @JavascriptInterface
    fun toggleBarrelRoll() = toggleFeature("barrelRoll")
    @JavascriptInterface
    fun toggleDynamicLight() = toggleFeature("dynamicLight")
    @JavascriptInterface
    fun toggleFreeCam() = post(toggleFreeCamOverlay)
    @JavascriptInterface
    fun togglePlayerRender() = toggleFeature("playerRender")
    @JavascriptInterface
    fun toggleDroppedItem3D() = toggleFeature("droppedItem3D")
    @JavascriptInterface
    fun toggleFirstPersonItemAnimation() = toggleFeature("firstPersonItemAnimation")
    @JavascriptInterface
    fun toggleToolGlow() = toggleFeature("toolGlow")

    @JavascriptInterface
    fun configurePlayerRenderLayers(fill: Double, wave: Double, haloRadius: Double): Boolean = try {
        FeatureRegistry.configure("playerRender", JSONObject().put("fill", fill).put("wave", wave)
            .put("haloRadius", haloRadius))
        true
    } catch (error: NativeFailure) {
        post { onFailure(requireNotNull(error.message)) }
        false
    }

    @JavascriptInterface
    fun getPlayerRenderLayers(): String = FeatureRegistry.query("playerRender").toString()

    @JavascriptInterface
    fun configureRenderScale(name: String, percent: Double): Boolean =
        RenderAppearanceBridge.configureScale(name, percent) { error -> post { onFailure(error) } }

    @JavascriptInterface
    fun getRenderScale(name: String): Int =
        RenderAppearanceBridge.getScale(name) { error -> post { onFailure(error) } }

    @JavascriptInterface
    fun configureRenderStyle(effectName: String, color: String, glowPercent: Double): Boolean =
        RenderAppearanceBridge.configureStyle(effectName, color, glowPercent) { error -> post { onFailure(error) } }

    @JavascriptInterface
    fun getRenderStyle(effectName: String): String =
        RenderAppearanceBridge.getStyle(effectName) { error -> post { onFailure(error) } }

    @JavascriptInterface
    fun getClientVisualSettings(): String =
        RenderAppearanceBridge.getClientSettings { error -> post { onFailure(error) } }

    @JavascriptInterface
    fun configureClientVisuals(settingsJson: String) {
        RenderAppearanceBridge.configureClient(settingsJson) { error -> post { onFailure(error) } }
    }

    @JavascriptInterface
    fun toggleSoundSubtitles() = post(soundSubtitles::toggle)

    @JavascriptInterface
    fun toggleSoundCompass() = post(soundCompass::toggle)

    @JavascriptInterface
    fun toggleSoundShaping() = toggleFeature("soundShaping")

    @JavascriptInterface
    fun toggleSpatialAudio() = toggleFeature("spatialAudio")

    @JavascriptInterface
    fun getRecentSounds(): String = try {
        FeatureRegistry.query("soundSubtitles", "recent").toString()
    } catch (error: NativeFailure) {
        JSONObject().put("ok", false).put("error", error.code).put("message", requireNotNull(error.message)).toString()
    }

    @JavascriptInterface
    fun getPreviewedShulker(): String = FeatureRegistry.query("shulkerPreview", "target").toString()

    @JavascriptInterface
    fun isMemoryAtlasEnabled(): Boolean = atlas.enabled()

    @JavascriptInterface
    fun getFeatureEnabled(feature: String): String {
        val input = JSONObject().put("feature", feature)
        return nativeData(Native.action("game", "getFeatureEnabled", input.toString())).toString()
    }

    @JavascriptInterface
    fun autofish() = post {
        try {
            FeatureRegistry.action("autoFishing", "enable")
        } catch (error: NativeFailure) {
            onFailure(error.message ?: "自动钓鱼不可用")
        }
    }

    @JavascriptInterface
    fun getFishingStatistics(): String = FeatureRegistry.query("autoFishing", "statistics").toString()

    private fun toggleFeature(id: String) = post {
        try {
            FeatureRegistry.toggle(id)
        } catch (error: NativeFailure) {
            onFailure(requireNotNull(error.message))
        }
    }

    @JavascriptInterface
    fun toggleHitEffect() = toggleFeature("hitEffect")

    @JavascriptInterface
    fun toggleMotionTrails() = toggleFeature("movementTrail")

    @JavascriptInterface
    fun toggleNightSkyWonder() = toggleFeature("nightSkyWonder")

    @JavascriptInterface
    fun toggleUnderwaterCaustics() = toggleFeature("underwaterCaustics")

    @JavascriptInterface
    fun toggleDeathDissolve() = toggleFeature("deathDissolve")

    @JavascriptInterface
    fun toggleWeatherEnhancement() = toggleFeature("weatherEnhancement")

    @JavascriptInterface
    fun toggleEntityOutline() = toggleFeature("entityOutline")

    @JavascriptInterface
    fun toggleSubtleEffects() = toggleFeature("subtleEffects")

    @JavascriptInterface
    fun toggleWeaponActionTrail() = toggleFeature("weaponActionTrail")

    @JavascriptInterface
    fun toggleHeartTrail() = toggleFeature("heartTrail")

    @JavascriptInterface
    fun toggleDepthOfField() = toggleFeature("depthOfField")

    @JavascriptInterface
    fun toggleDepthOfField(ignoredStrength: Double) = toggleFeature("depthOfField")

    @JavascriptInterface
    fun toggleDepthOfField(ignoredStrength: Double, ignoredMaximumBlurPixels: Double) =
        toggleFeature("depthOfField")

    @JavascriptInterface
    fun toggleDepthOfField(pixelsPerRadianPerSecond: Double, maximumBlurPixels: Double,
        minimumAngularVelocity: Double) = post {
        try {
            FeatureRegistry.configure("depthOfField", depthOfFieldArguments(
                pixelsPerRadianPerSecond, maximumBlurPixels, minimumAngularVelocity))
            FeatureRegistry.action("depthOfField", "toggle")
        } catch (error: NativeFailure) {
            onFailure(error.message ?: "动态模糊配置失败")
        }
    }

    @JavascriptInterface
    fun getDepthOfFieldSettings(): String = FeatureRegistry.query("depthOfField", "status").toString()

    @JavascriptInterface
    fun configureDepthOfField(pixelsPerRadianPerSecond: Double, maximumBlurPixels: Double,
        minimumAngularVelocity: Double): Boolean = try {
        FeatureRegistry.configure("depthOfField", depthOfFieldArguments(
            pixelsPerRadianPerSecond, maximumBlurPixels, minimumAngularVelocity))
        true
    } catch (error: NativeFailure) {
        post { onFailure(error.message ?: "动态模糊配置失败") }
        false
    }

    private fun depthOfFieldArguments(pixels: Double, maximum: Double, minimum: Double) = JSONObject()
        .put("pixelsPerRadianPerSecond", Math.round(pixels).toInt())
        .put("maximumBlurPixels", Math.round(maximum).toInt())
        .put("minimumAngularVelocity", Math.round(minimum).toInt())

    @JavascriptInterface
    fun getHeartTrailSettings(): String = FeatureRegistry.query("heartTrail", "status").toString()

    @JavascriptInterface
    fun configureHeartTrail(intervalMs: Double, lifetimeMs: Double, sizePercent: Double,
        risePercent: Double): Boolean = try {
        FeatureRegistry.configure("heartTrail", JSONObject()
            .put("intervalMs", Math.round(intervalMs).toInt())
            .put("lifetimeMs", Math.round(lifetimeMs).toInt())
            .put("sizePercent", Math.round(sizePercent).toInt())
            .put("risePercent", Math.round(risePercent).toInt()))
        true
    } catch (error: NativeFailure) {
        post { onFailure(error.message ?: "爱心拖尾配置失败") }
        false
    }

    @JavascriptInterface
    fun toggleTrajectoryPreview() = post {
        try {
            FeatureRegistry.toggle("trajectoryPreview")
        } catch (error: NativeFailure) {
            onFailure(error.message ?: "抛物线显示不可用")
        }
    }

    @JavascriptInterface
    fun toggleHotbarRefill() = post {
        try {
            FeatureRegistry.toggle("hotbarRefill")
        } catch (error: NativeFailure) {
            onFailure(error.message!!)
        }
    }

    @JavascriptInterface
    fun toggleAutoTool() = post {
        try {
            FeatureRegistry.toggle("autoTool")
        } catch (error: NativeFailure) {
            onFailure(error.message!!)
        }
    }

    @JavascriptInterface
    fun toggleAutoFarmer() = post {
        try {
            FeatureRegistry.toggle("autoFarmer")
        } catch (error: NativeFailure) {
            onFailure(error.message!!)
        }
    }

    @JavascriptInterface
    fun toggleAutoBreed() = post {
        try {
            FeatureRegistry.toggle("autoBreed")
        } catch (error: NativeFailure) {
            onFailure(error.message!!)
        }
    }

    @JavascriptInterface
    fun openMemoryAtlas() = post(atlas::open)

    @JavascriptInterface
    fun toggleMemoryAtlas() = post(atlas::toggle)

    @JavascriptInterface
    fun requestAtlasTravelState(): String = gameQuery("requestAtlasTravelState")

    @JavascriptInterface
    fun importLocalScript(): Boolean = scripts.importLocalScript()

    @JavascriptInterface
    fun importLocalScriptFile(name: String): Boolean = scripts.importLocalScriptFile(name)

    @JavascriptInterface
    fun importRemoteScript(name: String, url: String): Boolean = scripts.importRemoteScript(name, url)

    @JavascriptInterface
    fun getLocalScriptSources(): String = try {
        nativeData(Native.query("scripts", "sources")).toString()
    } catch (error: NativeFailure) { JSONObject().put("error", error.message).toString() }

    @JavascriptInterface
    fun getLocalScripts(): String = nativeData(Native.query("scripts", "status")).toString()

    @JavascriptInterface
    fun runLocalScript(name: String): Boolean = scriptAction("start", name)

    @JavascriptInterface
    fun stopLocalScript(name: String): Boolean = scriptAction("stop", name)

    @JavascriptInterface
    fun removeLocalScript(name: String): Boolean = scriptAction("remove", name)

    private fun scriptAction(action: String, name: String): Boolean = try {
        nativeData(Native.action("scripts", action, JSONObject().put("name", name).toString())).getBoolean("accepted")
    } catch (_: NativeFailure) { false }

    @JavascriptInterface
    fun requestPackLibrary(): String = try {
        policy?.query("requestPackLibrary", JSONObject())?.getString("ticket") ?: ""
    } catch (_: NativeFailure) { "" }

    @JavascriptInterface
    fun requestWorldIdentity(): String = try {
        policy?.query("requestWorldIdentity", JSONObject())?.getString("ticket") ?: ""
    } catch (_: NativeFailure) { "" }

    @JavascriptInterface
    fun requestPlayerInventory(): String = try {
        policy?.query("requestPlayerInventory", JSONObject())?.getString("ticket") ?: ""
    } catch (_: NativeFailure) { "" }

    @JavascriptInterface
    fun requestPlayerEnvironment(): String = try {
        policy?.query("requestPlayerEnvironment", JSONObject())?.getString("ticket") ?: ""
    } catch (_: NativeFailure) { "" }

    @JavascriptInterface
    fun requestBlockAtOffset(dx: Int, dy: Int, dz: Int): String = gameQuery("requestBlockAtOffset", dx, dy, dz)

    @JavascriptInterface
    fun requestBlockState(dx: Int, dy: Int, dz: Int, property: String): String = gameQuery("requestBlockState", dx, dy, dz, property)

    @JavascriptInterface
    fun requestBlockBatch(offsetsJson: String): String = gameQuery("requestBlockBatch", offsetsJson)

    @JavascriptInterface
    fun requestBlockDetails(offsetsJson: String, fields: Int): String = gameQuery("requestBlockDetails", offsetsJson, fields)

    @JavascriptInterface
    fun requestWorldBlockBatch(positionsJson: String, fields: Int, worldRevision: String): String =
        gameQuery("requestWorldBlockBatch", positionsJson, fields, worldRevision)

    @JavascriptInterface
    fun requestBlockRay(x1: Double, y1: Double, z1: Double, x2: Double, y2: Double, z2: Double): String =
        gameQuery("requestBlockRay", x1, y1, z1, x2, y2, z2)

    @JavascriptInterface
    fun requestRegionBlocks(minX: Int, minY: Int, minZ: Int, maxX: Int, maxY: Int, maxZ: Int,
        offset: Int, limit: Int, worldRevision: String): String =
        gameQuery("requestRegionBlocks", minX, minY, minZ, maxX, maxY, maxZ, offset, limit, worldRevision)

    @JavascriptInterface
    fun requestColumnBatch(offsetsJson: String): String = gameQuery("requestColumnBatch", offsetsJson)

    @JavascriptInterface
    fun requestSurfaceBatch(positionsJson: String, worldRevision: String): String =
        gameQuery("requestSurfaceBatch", positionsJson, worldRevision)

    @JavascriptInterface
    fun requestRecipeCatalog(): String = gameQuery("requestRecipeCatalog")

    @JavascriptInterface
    fun requestStructureCandidate(seed: String, type: Int, x: Int, z: Int): String =
        gameQuery("requestStructureCandidate", seed, type, x, z)

    @JavascriptInterface
    fun requestRecipeById(id: String): String = gameQuery("requestRecipeById", id)

    @JavascriptInterface
    fun requestStationRecipes(station: String, offset: Int, limit: Int): String =
        gameQuery("requestStationRecipes", station, offset, limit)

    @JavascriptInterface
    fun requestItemRecipes(id: String, aux: Int): String = gameQuery("requestItemRecipes", id, aux)

    @JavascriptInterface
    fun requestCraftingPlan(id: String, aux: Int, quantity: Int, snapshotJson: String): String =
        gameQuery("requestCraftingPlan", id, aux, quantity, snapshotJson)

    @JavascriptInterface
    fun requestRecipeUses(id: String, aux: Int, offset: Int, limit: Int): String =
        gameQuery("requestRecipeUses", id, aux, offset, limit)

    @JavascriptInterface
    fun requestCatalogSearch(text: String, offset: Int, limit: Int): String =
        gameQuery("requestCatalogSearch", text, offset, limit)

    private fun gameQuery(operation: String, vararg values: Any): String = try {
        val arguments = JSONObject().put("arguments", JSONArray(listOf(operation) + values))
        policy?.query(operation, arguments)?.getString("ticket") ?: ""
    } catch (_: NativeFailure) { "" }

    @JavascriptInterface
    fun getGameCompatibilityStatus(): String = nativeData(Native.query("game", "status")).toString()

    @JavascriptInterface
    fun getItemDisplayName(identifier: String, aux: Int): String = ChestStore.itemName(identifier, aux)

    @JavascriptInterface
    fun takeGameQueryResult(ticket: String): String = try {
        policy?.query("take", JSONObject().put("ticket", ticket))?.toString() ?: UNAVAILABLE
    } catch (_: NativeFailure) { UNAVAILABLE }

    @JavascriptInterface
    fun getInventorySlot(snapshotJson: String, slot: Int): String = inventory("getInventorySlot", snapshotJson, slot)

    @JavascriptInterface
    fun getHeldItem(snapshotJson: String): String = inventory("getHeldItem", snapshotJson)

    @JavascriptInterface
    fun findInventoryItems(snapshotJson: String, id: String, aux: Int): String = inventory("findInventoryItems", snapshotJson, id, aux)

    @JavascriptInterface
    fun summarizeInventory(snapshotJson: String): String = inventory("summarizeInventory", snapshotJson)

    @JavascriptInterface
    fun diffInventory(previousJson: String, currentJson: String): String = inventory("diffInventory", previousJson, currentJson)

    private fun inventory(operation: String, vararg values: Any): String {
        val arguments = JSONObject().put("arguments", JSONArray(listOf(operation) + values))
        return nativeData(Native.action("inventorySnapshot", operation, arguments.toString())).toString()
    }

    @JavascriptInterface
    fun createSubContainer(name: String?, width: Int, height: Int, draggable: Boolean, url: String?) =
        createSubContainer(name, width, height, draggable, url, -1, -1)

    @JavascriptInterface
    fun createSubContainer(name: String?, width: Int, height: Int, draggable: Boolean, url: String?, xPercent: Int, yPercent: Int) =
        post { containers()?.create(name, width, height, draggable, url, xPercent, yPercent) }

    @JavascriptInterface
    fun closeSubContainer(name: String?) = post { containers()?.close(name, reportMissing = true) }

    @JavascriptInterface
    fun hideSubContainer(name: String?) = post { containers()?.visible(name, false) }

    @JavascriptInterface
    fun showSubContainer(name: String?) = post { containers()?.visible(name, true) }

    @get:JavascriptInterface
    val subContainerStates: String get() = containers()?.states ?: "{}"

    @JavascriptInterface
    fun getContainerInfo(name: String?): String = containers()?.info(name) ?: "{}"

    @JavascriptInterface
    fun resizeSubContainer(name: String?, width: Int, height: Int) = post { containers()?.resize(name, width, height) }

    @JavascriptInterface
    fun setSubContainerPosition(name: String?, xPercent: Int, yPercent: Int) = post { containers()?.move(name, xPercent, yPercent) }

    @JavascriptInterface
    fun setSubContainerDraggable(name: String?, enabled: Boolean) = post { containers()?.draggable(name, enabled) }

    @JavascriptInterface
    fun loadSubContainerUrl(name: String?, url: String?) = post { containers()?.load(name, url) }

    @JavascriptInterface
    fun setSubContainerClickThrough(name: String?, enabled: Boolean) = post { containers()?.clickThrough(name, enabled) }

    private fun post(action: () -> Unit) {
        main.post { if (attached) action() }
    }

    fun detach() {
        attached = false
    }

    private companion object {
        const val UNAVAILABLE = "{\"status\":\"unavailable\"}"
    }
}
