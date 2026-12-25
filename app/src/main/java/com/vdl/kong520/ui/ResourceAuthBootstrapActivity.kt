package com.vdl.kong520.ui

import android.app.Activity
import android.content.pm.PackageManager
import android.os.Bundle
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import com.vdl.kong520.app.CrashCollector
import com.vdl.kong520.app.ModuleConfig
import com.vdl.kong520.app.ModuleLifecycle
import com.vdl.kong520.app.StartupCoordinator
import com.vdl.kong520.bridge.NativeHost
import com.vdl.kong520.edition.Edition
import com.vdl.kong520.edition.LoginHost
import kotlin.system.exitProcess

class ResourceAuthBootstrapActivity : Activity() {
    private data class RetainedCoordinator(val value: StartupCoordinator)

    companion object {
        private var retained: RetainedCoordinator? = null
    }

    private lateinit var coordinator: StartupCoordinator
    private lateinit var launcherView: GameStartupLauncherView
    private lateinit var loginContainer: FrameLayout
    private lateinit var resourcePanel: ResourcePanel
    private var loginHost: LoginHost? = null
    private var displayingLogin = Edition.supportsLogin
    private var resumed = false
    private var lastLoggedMessage = ""
    private var lastLoggedError = ""
    private var modVersion = ""
    private var gameVersion = "3.10.5"
    private var pendingBranchPicker = false

    override fun onCreate(savedInstanceState: Bundle?) {
        setTheme(android.R.style.Theme_DeviceDefault_NoActionBar_Fullscreen)
        super.onCreate(null)
        CrashCollector.initialize(this)
        ModuleLifecycle.register(application)
        gameVersion = readGameVersion()
        coordinator = retained?.value ?: StartupCoordinator(this)
        retained = RetainedCoordinator(coordinator)
        resourcePanel = ResourcePanel(this)
        createView()
        coordinator.observe(::render)
        if (!coordinator.state.initialized && coordinator.state.error.isEmpty()) {
            StartupLogStore.record("启动冷启动引导与核心组件初始化")
            coordinator.initialize()
        }
    }

    private fun createView() {
        launcherView = GameStartupLauncherView(this).apply {
            visibility = if (Edition.supportsLogin) View.GONE else View.VISIBLE
            bindCallbacks(GameStartupLauncherView.Callbacks(
                onLaunch = {
                    StartupLogStore.record("准备放行游戏主入口")
                    coordinator.launch()
                },
                onRetryInit = {
                    StartupLogStore.record("重试核心组件初始化")
                    coordinator.initialize()
                },
                onDownloadMain = {
                    if (Edition.supportsRemoteResources) {
                        StartupLogStore.record("开始下载主资源包更新")
                        coordinator.resource("downloadMain")
                    }
                },
                onApplyCache = {
                    StartupLogStore.record("应用本地资源包缓存")
                    coordinator.resource("applyCache")
                },
                onCheckUpdates = {
                    if (Edition.supportsRemoteResources) {
                        StartupLogStore.record("检查远端资源更新")
                        coordinator.refresh()
                    }
                },
                onLoadBranches = {
                    if (Edition.supportsRemoteBranches) {
                        StartupLogStore.record("刷新可用资源分支列表")
                        coordinator.loadBranches()
                    }
                },
                onSelectBranch = ::showBranchPicker,
                onOpenPackManager = resourcePanel::openResourcePackManager,
                onCancelTask = {
                    StartupLogStore.record("请求取消当前资源任务")
                    coordinator.cancel()
                },
                onExit = ::exitLauncher
            ))
        }
        loginContainer = FrameLayout(this)
        val saved = coordinator.login
        loginHost = Edition.createLoginHost(
            this, ModuleConfig.read(this), saved.card, saved.remembered,
            coordinator::login, ::exitLauncher
        )?.also { loginContainer.addView(it.view) }
        loginContainer.visibility = if (loginHost != null) View.VISIBLE else View.GONE
        setContentView(FrameLayout(this).apply {
            addView(loginContainer, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
            addView(launcherView, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
        })
    }

    private fun showBranchPicker() {
        if (!Edition.supportsRemoteBranches) return
        val branches = coordinator.state.branches
        if (branches.isEmpty()) {
            pendingBranchPicker = true
            StartupLogStore.record("拉取可用资源分支列表")
            coordinator.loadBranches()
            return
        }
        pendingBranchPicker = false
        KraftDialog.items(this, "选择资源分支", branches.toTypedArray(), onSelected = { index ->
            StartupLogStore.record("下载资源分支：${branches[index]}")
            coordinator.downloadBranch(index)
        }).show()
    }

    private fun exitLauncher() {
        finish()
        if (NativeHost.initialized && Edition.exitProcessOnDismiss(NativeHost.config)) exitProcess(0)
    }

    private fun render(state: StartupCoordinator.State) {
        if (state.initialized && NativeHost.initialized) {
            launcherView.setWelcomeTitle(NativeHost.config.welcomeTitle)
            if (state.clientVersion.isNotEmpty()) modVersion = state.clientVersion
        }
        if (state.message.isNotEmpty() && state.message != lastLoggedMessage) {
            lastLoggedMessage = state.message
            StartupLogStore.record(state.message)
        }
        if (state.error.isNotEmpty() && state.error != lastLoggedError) {
            lastLoggedError = state.error
            StartupLogStore.record(state.error, error = true)
        }
        val showLogin = loginHost != null && !(state.initialized && state.authorized)
        val showLauncher = !showLogin
        if (showLogin != displayingLogin) {
            displayingLogin = showLogin
            if (showLogin && resumed) loginHost?.resume() else loginHost?.pause()
        }
        loginHost?.render(state)
        loginContainer.visibility = if (showLogin) View.VISIBLE else View.GONE
        launcherView.visibility = if (showLauncher) View.VISIBLE else View.GONE
        if (showLauncher) {
            launcherView.renderCoordinatorState(state, modVersion, gameVersion)
            if (pendingBranchPicker && !state.busy && state.branches.isNotEmpty()) {
                showBranchPicker()
            } else if (pendingBranchPicker && !state.busy && state.error.isNotEmpty()) {
                pendingBranchPicker = false
            }
        }
        if (state.launchReady && coordinator.releaseLaunch()) {
            StartupLogStore.record("已放行主 Activity，武装冷启动接管遮罩")
            GameStartupProgressOverlay.arm(
                application,
                GameStartupProgressOverlay.Meta(modVersion, gameVersion, state.notice, state.branches.size)
            )
            recreate()
        }
    }

    private fun readGameVersion(): String = try {
        packageManager.getPackageInfo(packageName, 0).versionName.orEmpty().ifBlank { "3.10.5" }
    } catch (_: PackageManager.NameNotFoundException) {
        "3.10.5"
    }

    override fun onResume() {
        super.onResume()
        resumed = true
        if (displayingLogin) loginHost?.resume()
    }

    override fun onPause() {
        resumed = false
        if (displayingLogin) loginHost?.pause()
        super.onPause()
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) KraftKit.applyFullscreenWindow(window)
    }

    @Deprecated("Activity back navigation")
    override fun onBackPressed() {
        if (launcherView.isLogModalOpen()) {
            launcherView.closeLogModal()
            return
        }
        super.onBackPressed()
    }

    override fun onDestroy() {
        launcherView.closeLogModal()
        resourcePanel.close()
        loginHost?.close()
        coordinator.detach()
        if (isChangingConfigurations) {
            retained = RetainedCoordinator(coordinator)
        } else {
            if (retained?.value === coordinator) retained = null
            coordinator.close()
        }
        super.onDestroy()
    }
}
