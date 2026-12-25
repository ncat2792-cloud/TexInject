package com.vdl.kong520.web

import android.app.Activity
import android.app.Dialog
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.view.Gravity
import android.view.View
import android.widget.FrameLayout
import android.widget.TextView
import com.vdl.kong520.app.ModuleConfig
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.nativeData
import com.vdl.kong520.edition.Edition
import com.vdl.kong520.feature.FeatureRegistry
import com.vdl.kong520.feature.FeatureSettings
import com.vdl.kong520.ui.CrosshairOverlay
import com.vdl.kong520.ui.FeatureListOverlay
import com.vdl.kong520.ui.ItemInfoOverlay
import com.vdl.kong520.ui.FpsOverlay
import com.vdl.kong520.ui.FreeCamOverlay
import com.vdl.kong520.ui.CraftingPanel
import com.vdl.kong520.ui.ChestMemoryPanel
import com.vdl.kong520.ui.ChestPagerController
import com.vdl.kong520.ui.MemoryAtlas
import com.vdl.kong520.ui.MusicPanel
import com.vdl.kong520.ui.KraftSurface
import com.vdl.kong520.ui.KraftToast
import com.vdl.kong520.ui.ModuleAppearance
import com.vdl.kong520.ui.BuildExportPanel
import com.vdl.kong520.ui.BuildImportPanel
import com.vdl.kong520.ui.BuildProjectionPanel
import com.vdl.kong520.ui.BuildingToolsPopup
import com.vdl.kong520.ui.PixelArtPanel
import java.io.File
import com.vdl.kong520.ui.KraftConsoleDialog
import com.vdl.kong520.ui.KraftFloatingChips
import com.vdl.kong520.ui.ResourcePanel
import com.vdl.kong520.ui.ScriptOverlay
import com.vdl.kong520.ui.ScriptsPanel
import com.vdl.kong520.ui.ShulkerOverlay
import com.vdl.kong520.ui.SoundCompassOverlay
import com.vdl.kong520.ui.SoundSubtitlesOverlay
import com.vdl.kong520.ui.Watermark
import org.json.JSONObject
import java.util.concurrent.Executors

internal class WebPanel(private val activity: Activity, private val fps: FpsOverlay) {
    private enum class Phase { PROBING, LOADING, READY, FALLBACK, CLOSED }
    private val main = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadExecutor()
    private val config = ModuleConfig.read(activity).values
    private val resources = ResourcePanel(activity)
    private val scripts = ScriptsPanel(activity)
    private val scriptOverlay = ScriptOverlay(activity)
    private val crosshair = CrosshairOverlay(activity, ::message)
    private val shulker = ShulkerOverlay(activity, ::message)
    private val itemInfo = ItemInfoOverlay(activity, ::message)
    private val soundSubtitles = SoundSubtitlesOverlay(activity, ::message)
    private val soundCompass = SoundCompassOverlay(activity, ::message)
    private val freeCam = FreeCamOverlay(activity, ::message)
    private val featureList = FeatureListOverlay(activity) { fps.isShowing }
    private val chestPager = ChestPagerController(activity, worker, ::showTool, ::message)
    private val atlas = MemoryAtlas(activity, ::hide, ::message)
    private val floatingChips = KraftFloatingChips(activity)
    private val decor = activity.window.decorView as FrameLayout
    private var phase = Phase.PROBING
    private var openRequested = false
    private var resumed = false
    private var watermark: Watermark? = null
    private var overlay: FrameLayout? = null
    private var page: WebPage? = null
    @Volatile private var children: SubContainers? = null
    private var fallback: KraftConsoleDialog? = null
    private var appearance: Dialog? = null
    private var toolDialog: Dialog? = null
    private val timeout = Runnable { if (phase == Phase.LOADING) fail("load timeout") }

    fun start() {
        worker.execute {
            val text = Edition.fetchWatermarkText()
            main.post { if (phase != Phase.CLOSED) watermark = Watermark(activity, text, ::toggle) }
            try {
                val url = Edition.probeRemoteWebUiUrl()
                main.post {
                    if (phase == Phase.PROBING) {
                        if (url != null) load(url) else fail("local console edition")
                    }
                }
            } catch (error: NativeFailure) {
                main.post { if (phase == Phase.PROBING) fail(error.message.orEmpty()) }
            }
        }
    }

    private fun bridge(policy: WebPolicy) = JsBridge(fps, resources, scripts, ::openChecklist, ::openChests,
        ::openChestPager, atlas, crosshair, shulker, soundSubtitles, soundCompass,
        { children }, ::message, ::openBuildingTool, freeCam::toggle, policy)

    private fun openChecklist() = showTool(CraftingPanel(activity, worker))
    private fun openChests() = showTool(ChestMemoryPanel(activity, worker))
    private fun openChestPager() = chestPager.open(enableIfDisabled = true)

    private fun openBuildingTool(kind: String) = when (kind) {
        "import" -> openBuildImport()
        "export" -> openBuildExport()
        "projection" -> openBuildProjection()
        "pixelArt" -> openPixelArt()
        "music" -> openMusic(null)
        else -> showTool(BuildingToolsPopup(activity, ::openBuildImport, ::openPixelArt,
            ::openBuildExport, ::openBuildProjection) { openMusic(null) }.open())
    }

    private fun openBuildImport() = showTool(BuildImportPanel(activity, worker, ::openMusic, ::message).open())
    private fun openBuildExport() = showTool(BuildExportPanel(activity, worker, ::message).open())
    private fun openBuildProjection() = showTool(BuildProjectionPanel(activity, worker, ::openPixelArt, ::message).open())
    private fun openPixelArt() = showTool(PixelArtPanel(activity, worker, ::openBuildProjection, ::message).open())
    private fun openMusic(initialFile: File?) = showTool(MusicPanel(activity, worker, ::message, initialFile).open())

    private fun showTool(dialog: Dialog) {
        if (phase == Phase.CLOSED) return
        hide()
        toolDialog?.dismiss()
        toolDialog = dialog
        dialog.setOnDismissListener { if (toolDialog === dialog) toolDialog = null }
        dialog.show()
    }

    private fun load(url: String) {
        phase = Phase.LOADING
        try {
            val web = WebPage(activity, url, ::bridge, ready = ::ready, failed = ::fail)
            page = web
            children = SubContainers(activity, web.policy.origin, ::bridge, ::notifyContainer)
            if (resumed) children!!.resume()
            val root = FrameLayout(activity).apply { visibility = View.INVISIBLE }
            overlay = root
            val metrics = activity.resources.displayMetrics
            val panel = FrameLayout(activity)
            panel.addView(web.view, FrameLayout.LayoutParams(-1, -1).apply { topMargin = dp(36) })
            val selector = TextView(activity).apply {
                text = "外观"
                gravity = Gravity.CENTER
                setTextColor(KraftSurface.title(activity))
                setPadding(dp(12), 0, dp(12), 0)
                setOnClickListener { selectAppearance() }
            }
            ModuleAppearance.observe(selector) {
                selector.background = KraftSurface(activity, KraftSurface.Role.CARD, deckled = false)
                selector.setTextColor(KraftSurface.title(activity))
            }
            panel.addView(selector, FrameLayout.LayoutParams(-2, dp(36), Gravity.TOP or Gravity.END))
            root.addView(panel, FrameLayout.LayoutParams(metrics.widthPixels * config.optInt("Width", 100) / 100,
                metrics.heightPixels * config.optInt("Height", 100) / 100, Gravity.CENTER))
            root.setOnTouchListener { _, _ -> true }
            decor.addView(root, FrameLayout.LayoutParams(-1, -1))
            main.postDelayed(timeout, 12_000)
            web.load(url)
        } catch (error: RuntimeException) { fail("WebView init ${error.javaClass.simpleName}") }
    }

    private fun ready() {
        if (phase != Phase.LOADING && phase != Phase.READY) return
        phase = Phase.READY
        main.removeCallbacks(timeout)
        if (openRequested) show()
        else if (!resumed || overlay!!.visibility != View.VISIBLE) page!!.view.onPause()
    }

    private fun toggle() {
        if (overlay?.visibility == View.VISIBLE || fallback?.isShowing() == true) { hide(); return }
        when (phase) {
            Phase.READY -> show()
            Phase.FALLBACK -> showFallback()
            Phase.PROBING, Phase.LOADING -> openRequested = true
            Phase.CLOSED -> Unit
        }
    }

    private fun show() {
        openRequested = false
        overlay!!.visibility = View.VISIBLE
        if (resumed) page!!.view.onResume()
    }

    private fun hide() {
        openRequested = false
        fallback?.dismiss()
        overlay?.visibility = View.INVISIBLE
        page?.view?.onPause()
    }

    private fun fail(reason: String) {
        if (phase == Phase.CLOSED || phase == Phase.FALLBACK) return
        val requested = openRequested || overlay?.visibility == View.VISIBLE
        phase = Phase.FALLBACK
        Log.w("InfiniteTexture", "远程 WebUI 不可用，切换到本地操作台 $reason")
        disposePage()
        openRequested = false
        if (requested) showFallback()
    }

    private fun showFallback() {
        val console = KraftConsoleDialog(
            activity = activity,
            worker = worker,
            featureSettings = FeatureSettings(activity, worker, ::showTool, ::message),
            floatingChips = floatingChips,
            actions = KraftConsoleDialog.Actions(
                toggleFps = {
                    try {
                        FeatureRegistry.toggle("fps")
                        fps.toggle()
                        featureList.refresh()
                    } catch (error: NativeFailure) {
                        message(requireNotNull(error.message))
                    }
                },
                isFpsEnabled = { fps.isShowing },
                toggleFeatureList = featureList::toggleList,
                isFeatureListEnabled = { featureList.isListVisible },
                toggleOverlay = mapOf(
                    "memoryAtlas" to atlas::toggle,
                    "crosshairBlockInfo" to crosshair::toggle,
                    "shulkerPreview" to shulker::toggle,
                    "itemInfoHud" to itemInfo::toggle,
                    "soundSubtitles" to soundSubtitles::toggle,
                    "soundCompass" to soundCompass::toggle,
                    "freeCam" to freeCam::toggle
                ),
                openAtlas = atlas::open,
                openScripts = { scripts.show() },
                openChecklist = ::openChecklist,
                openChests = ::openChests,
                openChestPager = ::openChestPager,
                openBuildImport = ::openBuildImport,
                openPixelArt = ::openPixelArt,
                openBuildExport = ::openBuildExport,
                openBuildProjection = ::openBuildProjection,
                openMusic = { openMusic(null) },
                loadMaterial = resources::loadMaterial,
                extractMaterial = resources::extractMaterial,
                openResourcePackManager = resources::openResourcePackManager,
                reloadResourcePacks = resources::reloadResourcePacks,
                deleteEn = resources::deleteEN,
                selectBranch = { Edition.selectBranch(resources) },
                selectAppearance = ::selectAppearance
            ),
            message = ::message
        )
        fallback = console
        console.show()
    }

    private fun notifyContainer(event: String, name: String) {
        page?.view?.evaluateJavascript("if(window.onSubContainerEvent){window.onSubContainerEvent(" +
            JSONObject.quote(event) + "," + JSONObject.quote(name) + ")}", null)
    }

    private fun selectAppearance() {
        appearance?.dismiss()
        appearance = ModuleAppearance.showSelector(activity)
    }

    fun refreshHud() {
        crosshair.refresh()
        shulker.refresh()
        itemInfo.refresh()
        soundSubtitles.refresh()
        soundCompass.refresh()
        freeCam.refresh()
        featureList.refresh()
    }

    fun pause() {
        if (!resumed) return
        resumed = false
        nativeData(Native.action("game", "pauseWorld", "{}"))
        scriptOverlay.pause()
        crosshair.pause()
        shulker.pause()
        itemInfo.pause()
        soundSubtitles.pause()
        soundCompass.pause()
        freeCam.pause()
        featureList.pause()
        atlas.pause()
        chestPager.pause()
        if (overlay?.visibility == View.VISIBLE) page?.view?.onPause()
        children?.pause()
    }

    fun resume() {
        if (resumed || phase == Phase.CLOSED) return
        resumed = true
        nativeData(Native.action("game", "resumeWorld", "{}"))
        scriptOverlay.resume()
        crosshair.resume()
        shulker.resume()
        itemInfo.resume()
        soundSubtitles.resume()
        soundCompass.resume()
        freeCam.resume()
        featureList.resume()
        atlas.resume()
        chestPager.resume()
        if (overlay?.visibility == View.VISIBLE) page?.view?.onResume()
        children?.resume()
    }

    private fun disposePage() {
        main.removeCallbacks(timeout)
        children?.close()
        children = null
        page?.close()
        page = null
        overlay?.let(decor::removeView)
        overlay = null
    }

    fun close() {
        phase = Phase.CLOSED
        nativeData(Native.action("game", "pauseWorld", "{}"))
        scriptOverlay.close()
        crosshair.close()
        shulker.close()
        itemInfo.close()
        soundSubtitles.close()
        soundCompass.close()
        freeCam.close()
        featureList.close()
        atlas.close()
        chestPager.pause()
        toolDialog?.dismiss()
        toolDialog = null
        resources.close()
        scripts.close()
        worker.shutdownNow()
        watermark?.close()
        watermark = null
        fallback?.dismiss()
        fallback = null
        floatingChips.close()
        appearance?.dismiss()
        appearance = null
        disposePage()
    }

    private fun message(text: String) { KraftToast.show(activity, text) }
    private fun dp(value: Int) = (value * activity.resources.displayMetrics.density + 0.5f).toInt()
}
