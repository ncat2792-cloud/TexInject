package com.vdl.kong520.ui

import android.app.Activity
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.text.TextUtils
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.app.StartupCoordinator
import com.vdl.kong520.edition.Edition
import kotlin.math.max
import kotlin.math.min

/**
 * Vintage Kraft Paper launcher dashboard matching legacy GameStartupLauncherView layout:
 * centered proportional 1000:670 stage card over DEEP kraft backdrop, wax seal header,
 * 0.96:1.94 sidebar + 2x2 FeatureCard grid with sub-codes & status badges, and footer links.
 */
internal class GameStartupLauncherView(activity: Activity) : FrameLayout(activity) {
    data class Callbacks(
        val onLaunch: () -> Unit,
        val onRetryInit: () -> Unit,
        val onDownloadMain: () -> Unit,
        val onApplyCache: () -> Unit,
        val onCheckUpdates: () -> Unit,
        val onLoadBranches: () -> Unit,
        val onSelectBranch: () -> Unit,
        val onOpenPackManager: () -> Unit,
        val onCancelTask: () -> Unit,
        val onExit: () -> Unit
    )

    private data class FeatureCard(
        val root: LinearLayout,
        val title: TextView,
        val code: TextView,
        val badge: TextView,
        val rule: View,
        val body: TextView,
        val extra: LinearLayout,
        val actions: LinearLayout,
        var badgeColor: Int
    )

    private data class VersionTile(val root: LinearLayout, val label: TextView, val value: TextView)

    private val dm = resources.displayMetrics
    private val compactPortrait = dm.heightPixels > dm.widthPixels && dm.widthPixels < KraftKit.dp(context, 620)
    private val availW = (dm.widthPixels - KraftKit.dp(context, 28)).coerceAtLeast(320)
    private val availH = (dm.heightPixels - KraftKit.dp(context, 28)).coerceAtLeast(320)
    private val scaleFactor = if (compactPortrait) {
        ((dm.widthPixels / dm.density) / 420f).coerceIn(0.82f, 1.12f)
    } else {
        (min(availW / 1000f, availH / 670f) / dm.density * 1.45f).coerceIn(0.76f, 1.24f)
    }

    private val logDialog = KraftLauncherLogDialog(activity)
    private var callbacks: Callbacks? = null
    private var onShowOriginal: (() -> Unit)? = null
    private var hostLaunchActive = false
    private var lastInitialized = false
    private var fullNoticeText = "正在加载公告…"

    private val stageCard = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }
    private val sealView = TextView(context)
    private val headerTitle = TextView(context)
    private val headerSub = TextView(context)
    private val statusBar = KraftLauncherStatusBar(context)
    private val accountBadge = TextView(context)
    private val toneButton = TextView(context)
    private val headerLogButton = TextView(context)

    private val releaseBanner = LinearLayout(context)
    private val releaseTag = TextView(context)
    private val releaseTitle = TextView(context)
    private val releaseSubtitle = TextView(context)
    private val checklistCard = LinearLayout(context)
    private val checkAuth = TextView(context)
    private val checkMain = TextView(context)
    private val checkChannel = TextView(context)
    private val modTile = createVersionTile("模块版本", "--")
    private val gameTile = createVersionTile("游戏版本", "--")
    private val errorBanner = TextView(context)
    private val primaryCta = TextView(context)
    private val logButton = TextView(context)
    private val secondaryRightButton = TextView(context)

    private val cardMain = createFeatureCard("主资源包", "MAIN PACK", 521)
    private val cardPacks = createFeatureCard("多包与分支", "PACKS & BRANCH", 541)
    private val cardNotice = createFeatureCard("系统公告", "NOTICE", 557)
    private val cardEnv = createFeatureCard("启动通道", "RUNTIME", 571)
    private val mainProgressTrack = KraftLauncherStatusBar(context)

    private val btnMainDownload = miniButton("下载更新", primary = true) { callbacks?.onDownloadMain?.invoke() }
    private val btnMainCache = miniButton("缓存解压", primary = false) { callbacks?.onApplyCache?.invoke() }
    private val btnMainCheck = miniButton("检查", primary = false) { callbacks?.onCheckUpdates?.invoke() }
    private val btnMainCancel = miniButton("取消", primary = false) { callbacks?.onCancelTask?.invoke() }
    private val btnPackManager = miniButton("多包管理", primary = false) { callbacks?.onOpenPackManager?.invoke() }
    private val btnBranchSelect = miniButton("切换分支", primary = false) { callbacks?.onSelectBranch?.invoke() }
    private val btnReadNotice = miniButton("阅读公告全文", primary = false) { showNoticeDialog() }
    private val btnOpenLogCard = miniButton("查看启动手账", primary = false) { openLogModal() }
    private val btnAppearanceCard = miniButton("纸张外观", primary = false) { openAppearance() }

    private val footerTone = TextView(context)
    private val footerGuide = TextView(context)
    private val footerAbout = TextView(context)

    init {
        stageCard.setPadding(u(20), u(14), u(20), u(12))
        stageCard.addView(buildHeader(), LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        stageCard.addView(KraftKit.giltRule(context), LinearLayout.LayoutParams(MATCH_PARENT, max(1, u(1))).apply {
            topMargin = u(10); bottomMargin = u(10)
        })
        val dashboard = buildDashboard()
        stageCard.addView(dashboard, LinearLayout.LayoutParams(MATCH_PARENT, if (compactPortrait) WRAP_CONTENT else 0, if (compactPortrait) 0f else 1f))
        stageCard.addView(KraftKit.giltRule(context), LinearLayout.LayoutParams(MATCH_PARENT, max(1, u(1))).apply {
            topMargin = u(9); bottomMargin = u(6)
        })
        stageCard.addView(buildFooter(), LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))

        if (compactPortrait) {
            val scroll = KraftKit.scrollView(context).apply {
                isFillViewport = true; isVerticalScrollBarEnabled = false
                setPadding(u(10), u(10), u(10), u(10))
                addView(stageCard, LayoutParams(MATCH_PARENT, WRAP_CONTENT))
            }
            addView(scroll, LayoutParams(MATCH_PARENT, MATCH_PARENT))
        } else {
            val targetW = min(availW, (availH * (1000f / 670f)).toInt()).coerceAtLeast(min(availW, KraftKit.dp(context, 560)))
            val targetH = min(availH, (targetW * (670f / 1000f)).toInt()).coerceAtLeast(min(availH, KraftKit.dp(context, 380)))
            addView(stageCard, LayoutParams(targetW, targetH, Gravity.CENTER))
        }
        ModuleAppearance.observe(this) { applyPalette() }
    }

    fun bindCallbacks(value: Callbacks) { callbacks = value }

    fun setWelcomeTitle(title: String) {
        headerTitle.text = title.ifBlank { "无尽纹理" }
        releaseTitle.text = "${headerTitle.text} · 启动台"
    }

    fun applyTakeoverMetadata(modVersion: String, gameVersion: String, notice: String, branchCount: Int) {
        setVersionValue(modTile, modVersion)
        setVersionValue(gameTile, gameVersion)
        fullNoticeText = notice.ifBlank { "暂无系统公告" }
        setCardBadge(cardNotice, if (notice.isNotBlank()) "已同步" else "待拉取", KraftKit.brass(context))
        cardNotice.body.text = fullNoticeText
        setCardBadge(cardPacks, if (branchCount > 0) "$branchCount 分支" else "多包", KraftKit.brass(context))
        cardPacks.body.text = if (branchCount > 0) "已加载 $branchCount 个可用分支，进入大厅后仍可管理资源包。"
        else "支持导入多套材质包或切换远端授权分支。"
    }

    fun openLogModal() = logDialog.show()
    fun closeLogModal() = logDialog.dismiss()
    fun isLogModalOpen(): Boolean = logDialog.isShowing()

    fun renderCoordinatorState(state: StartupCoordinator.State, modVersion: String, gameVersion: String) {
        hostLaunchActive = false; onShowOriginal = null; lastInitialized = state.initialized
        setVersionValue(modTile, modVersion); setVersionValue(gameTile, gameVersion)

        accountBadge.text = when {
            !state.initialized -> "初始化中"
            !Edition.supportsLogin -> "开源版"
            state.authorized -> "已验证"
            else -> "等待核验"
        }
        checkAuth.text = when {
            !Edition.supportsLogin -> "✓ 本地开源运行环境已就绪"
            state.authorized -> "✓ 身份核验与会话密钥已就绪"
            else -> "• 等待完成身份核验"
        }

        val pack = state.resource
        val activeReady = pack?.optBoolean("activeReady", false) == true
        val cacheExists = pack?.optBoolean("cacheExists", false) == true
        val localVersion = pack?.optString("localVersion", "").orEmpty().ifBlank { "未安装" }
        val remoteVersion = state.version?.optString("version", "").orEmpty()
        val phase = pack?.optString("phase", "idle").orEmpty()
        val current = pack?.optLong("current", 0L) ?: 0L
        val total = pack?.optLong("total", -1L) ?: -1L
        val pct = if (total > 0L) ((current * 100L) / total).toInt().coerceIn(0, 100) else null

        checkMain.text = if (activeReady) "✓ 主资源包已部署（$localVersion）"
        else if (cacheExists) "• 主资源包已缓存，待应用部署" else "• 主资源包尚未部署"
        checkChannel.text = if (state.busy) "• 正在执行：${state.message.ifBlank { "准备资源" }}"
        else if (state.authorized) "✓ 冷启动通道就绪，可直接启动游戏" else "• 核心组件准备中"

        val tone = when {
            state.error.isNotEmpty() -> KraftLauncherStatusBar.Tone.ERROR
            state.busy -> KraftLauncherStatusBar.Tone.MODULE
            else -> KraftLauncherStatusBar.Tone.IDLE
        }
        val statusText = state.error.ifEmpty { state.message.ifEmpty { "启动台就绪 · 可直接进入游戏" } }
        val badgeText = when {
            state.error.isNotEmpty() -> "异常"; pct != null && state.busy -> "$pct%"
            state.busy -> "处理中"; activeReady -> "就绪"; else -> "冷启动直载"
        }
        statusBar.update(statusText, badgeText, pct, state.busy && pct == null, tone)

        errorBanner.text = state.error
        errorBanner.visibility = if (state.error.isNotEmpty()) VISIBLE else GONE
        primaryCta.isEnabled = !state.busy; primaryCta.alpha = if (state.busy) 0.55f else 1f
        primaryCta.text = when {
            !state.initialized -> if (state.busy) "正在加载核心组件…" else "重新加载核心"
            state.busy -> state.message.ifEmpty { "正在准备游戏…" }
            else -> "启动游戏"
        }
        secondaryRightButton.text = "退出游戏"; secondaryRightButton.visibility = VISIBLE

        setCardBadge(cardMain, if (activeReady) "已就绪" else if (cacheExists) "有缓存" else "未部署",
            if (activeReady) KraftKit.mossOn(context) else KraftKit.brass(context))
        cardMain.body.text = buildString {
            append(if (activeReady) "状态：已部署" else "状态：未部署").append(" · 本地：").append(localVersion)
            if (remoteVersion.isNotEmpty()) append("\n远端版本：").append(remoteVersion)
            append("\n缓存：").append(if (cacheExists) "可用" else "无")
            if (phase.isNotEmpty() && phase != "idle") append(" · 阶段：").append(phaseLabel(phase))
        }
        if (state.busy && state.cancellable) {
            mainProgressTrack.visibility = VISIBLE
            mainProgressTrack.update(phaseLabel(phase), pct?.let { "$it%" } ?: "进行中", pct, pct == null, KraftLauncherStatusBar.Tone.MODULE)
        } else mainProgressTrack.visibility = GONE
        btnMainDownload.visibility = if (Edition.supportsRemoteResources) VISIBLE else GONE
        btnMainDownload.isEnabled = !state.busy && state.authorized
        btnMainCache.isEnabled = !state.busy && state.authorized
        btnMainCheck.visibility = if (Edition.supportsRemoteResources) VISIBLE else GONE
        btnMainCheck.isEnabled = !state.busy && state.authorized
        btnMainCancel.visibility = if (state.cancellable) VISIBLE else GONE; btnMainCancel.isEnabled = state.cancellable

        setCardBadge(cardPacks,
            if (!Edition.supportsRemoteBranches || state.branches.isEmpty()) "多包" else "${state.branches.size} 分支",
            KraftKit.brass(context))
        cardPacks.body.text = when {
            !Edition.supportsRemoteBranches -> "支持导入本地多套材质包与加密资源包，并调整加载优先级。"
            state.branches.isEmpty() -> "支持导入多套材质包或切换远端授权分支。"
            else -> "已加载 ${state.branches.size} 个可用分支，可在多包管理中调整优先级。"
        }
        btnPackManager.isEnabled = !state.busy && state.authorized
        btnBranchSelect.visibility = if (Edition.supportsRemoteBranches) VISIBLE else GONE
        btnBranchSelect.isEnabled = !state.busy && state.authorized

        fullNoticeText = state.notice.ifBlank { "暂无系统公告" }
        setCardBadge(cardNotice, if (state.notice.isNotBlank()) "已同步" else "待拉取", KraftKit.brass(context))
        cardNotice.body.text = fullNoticeText
        setCardBadge(cardEnv, if (state.authorized) "就绪" else "待核验",
            if (state.authorized) KraftKit.mossOn(context) else KraftKit.brass(context))
        cardEnv.body.text = "原生冷启动管线已接入，游戏拉起后将持续接管补丁与大厅加载进度。"
    }

    fun renderHostSnapshot(snapshot: GameStartupSnapshot, showOriginal: () -> Unit) {
        hostLaunchActive = true; onShowOriginal = showOriginal
        accountBadge.text = "游戏启动中"
        releaseSubtitle.text = "正在接管客户端冷启动与补丁流程，进入大厅后自动切入画面"

        val pct = if (snapshot.downloadPercent in 0..100) snapshot.downloadPercent else snapshot.progress
        val speed = snapshot.speedText()
        val trailing = buildString { append(pct.coerceIn(0, 100)).append('%'); if (speed.isNotEmpty()) append(" · ").append(speed) }
        val tone = if (snapshot.failed) KraftLauncherStatusBar.Tone.ERROR else KraftLauncherStatusBar.Tone.HOST
        statusBar.update(snapshot.statusMessage, trailing, pct, !snapshot.failed && pct <= 5, tone)

        checkAuth.text = "✓ 已放行游戏主入口"
        checkMain.text = if (snapshot.patchState == "complete" || snapshot.stage >= 4) "✓ 补丁与资源校验完成" else "• 补丁阶段：${snapshot.patchState}"
        checkChannel.text = if (snapshot.cocosReady) "✓ 3.10.5 启动场景观察器已挂载" else "• 正在等待引擎场景初始化"

        errorBanner.visibility = if (snapshot.failed) VISIBLE else GONE
        errorBanner.text = if (snapshot.failed) snapshot.statusMessage else ""
        primaryCta.isEnabled = false; primaryCta.alpha = 0.72f; primaryCta.text = snapshot.statusMessage
        secondaryRightButton.text = "查看原版界面"; secondaryRightButton.visibility = VISIBLE

        setCardBadge(cardMain, "$pct%", if (snapshot.failed) KraftKit.vermilion(context) else KraftKit.mossOn(context))
        cardMain.body.text = if (snapshot.downloadTotalBytes > 0L) {
            "正在下载官方资源：${snapshot.downloadCurrentBytes / 1048576L} / ${snapshot.downloadTotalBytes / 1048576L} MiB" +
                if (speed.isNotEmpty()) "（$speed）" else ""
        } else "原生补丁与资源校验正在进行，请保持网络畅通。"
        mainProgressTrack.visibility = VISIBLE
        mainProgressTrack.update(snapshot.statusMessage, trailing, pct, !snapshot.failed && pct <= 5, tone)

        setCardBadge(cardEnv, "#${snapshot.stage}", KraftKit.vermilion(context))
        cardEnv.body.text = "当前阶段：#${snapshot.stage} · 状态：${snapshot.patchState}\n如遇官方验证码或账号弹窗将自动暂让。"
        listOf(btnMainDownload, btnMainCache, btnMainCheck, btnPackManager, btnBranchSelect).forEach {
            it.isEnabled = false; it.alpha = 0.45f
        }
        btnMainCancel.visibility = GONE
    }

    private fun buildHeader(): LinearLayout {
        val bar = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        sealView.apply { text = "印"; gravity = Gravity.CENTER; textSize = sp(13f); typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD) }
        bar.addView(sealView, LinearLayout.LayoutParams(u(32), u(32)))

        val titleCol = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL; gravity = Gravity.CENTER_VERTICAL }
        headerTitle.apply { text = "无尽纹理"; textSize = sp(14.5f); typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD); setSingleLine(true) }
        headerSub.apply { text = "KRAFT LAUNCHER"; textSize = sp(8.5f); typeface = Typeface.MONOSPACE; setSingleLine(true) }
        titleCol.addView(headerTitle, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
        titleCol.addView(headerSub, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
        bar.addView(titleCol, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { leftMargin = u(9); rightMargin = u(12) })
        bar.addView(statusBar, LinearLayout.LayoutParams(0, u(32), 1f))

        accountBadge.apply {
            text = "初始化中"; textSize = sp(10.5f); typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setPadding(u(9), u(5), u(9), u(5)); setSingleLine(true)
        }
        bar.addView(accountBadge, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { leftMargin = u(10) })

        styleTopBtn(toneButton, "夜纸") { ModuleAppearance.toggleDayNight(context) }
        bar.addView(toneButton, LinearLayout.LayoutParams(WRAP_CONTENT, u(30)).apply { leftMargin = u(6) })
        styleTopBtn(headerLogButton, "手账") { openLogModal() }
        bar.addView(headerLogButton, LinearLayout.LayoutParams(WRAP_CONTENT, u(30)).apply { leftMargin = u(6) })
        return bar
    }

    private fun buildDashboard(): LinearLayout {
        val home = LinearLayout(context).apply { orientation = if (compactPortrait) LinearLayout.VERTICAL else LinearLayout.HORIZONTAL }
        val sidebar = buildSidebar()
        val grid = buildCardGrid()
        if (compactPortrait) {
            home.addView(sidebar, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
            home.addView(grid, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = u(10) })
        } else {
            home.addView(sidebar, LinearLayout.LayoutParams(0, MATCH_PARENT, 0.96f))
            home.addView(grid, LinearLayout.LayoutParams(0, MATCH_PARENT, 1.94f).apply { leftMargin = u(12) })
        }
        return home
    }

    private fun buildSidebar(): LinearLayout {
        val sidebar = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }
        releaseBanner.apply { orientation = LinearLayout.VERTICAL; setPadding(u(14), u(11), u(14), u(11)) }
        releaseTag.apply { text = "COLD START · 3.10.5"; textSize = sp(9.5f); typeface = Typeface.MONOSPACE; setPadding(u(8), u(3), u(8), u(3)) }
        releaseTitle.apply { text = "无尽纹理 · 启动台"; textSize = sp(16f); typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD) }
        releaseSubtitle.apply { text = "冷启动资源准备就绪后即可进入大厅"; textSize = sp(11f); setLineSpacing(u(2).toFloat(), 1f) }
        releaseBanner.addView(releaseTag, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
        releaseBanner.addView(releaseTitle, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = u(6) })
        releaseBanner.addView(releaseSubtitle, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = u(3) })
        sidebar.addView(releaseBanner, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))

        checklistCard.apply { orientation = LinearLayout.VERTICAL; setPadding(u(14), u(9), u(14), u(9)) }
        listOf(checkAuth, checkMain, checkChannel).forEachIndexed { idx, row ->
            row.textSize = sp(11.2f); row.setSingleLine(true); row.ellipsize = TextUtils.TruncateAt.END
            checklistCard.addView(row, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { if (idx > 0) topMargin = u(4) })
        }
        sidebar.addView(checklistCard, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = u(7) })

        val versionRow = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL }
        versionRow.addView(modTile.root, LinearLayout.LayoutParams(0, WRAP_CONTENT, 0.80f))
        versionRow.addView(gameTile.root, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1.20f).apply { leftMargin = u(8) })
        sidebar.addView(versionRow, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = u(7) })

        errorBanner.apply { textSize = sp(11f); setPadding(u(10), u(6), u(10), u(6)); visibility = GONE }
        sidebar.addView(errorBanner, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = u(7) })
        if (!compactPortrait) sidebar.addView(View(context), LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))

        primaryCta.apply {
            text = "启动游戏"; gravity = Gravity.CENTER; textSize = sp(15f); setSingleLine(true); ellipsize = TextUtils.TruncateAt.END
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD); setPadding(u(12), 0, u(12), 0)
            KraftKit.bindPressFeedback(this)
            setOnClickListener {
                if (hostLaunchActive) return@setOnClickListener
                if (lastInitialized) callbacks?.onLaunch?.invoke() else callbacks?.onRetryInit?.invoke()
            }
        }
        sidebar.addView(primaryCta, LinearLayout.LayoutParams(MATCH_PARENT, u(42)).apply { topMargin = u(9) })

        styleTopBtn(logButton, "启动手账") { openLogModal() }
        styleTopBtn(secondaryRightButton, "退出游戏") {
            if (hostLaunchActive) onShowOriginal?.invoke() else callbacks?.onExit?.invoke()
        }
        val secondaryRow = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL }
        secondaryRow.addView(logButton, LinearLayout.LayoutParams(0, u(33), 1f))
        secondaryRow.addView(secondaryRightButton, LinearLayout.LayoutParams(0, u(33), 1f).apply { leftMargin = u(8) })
        sidebar.addView(secondaryRow, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = u(6) })
        return sidebar
    }

    private fun buildCardGrid(): LinearLayout {
        val grid = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }
        mainProgressTrack.visibility = GONE
        cardMain.extra.addView(mainProgressTrack, LinearLayout.LayoutParams(MATCH_PARENT, u(24)).apply { topMargin = u(6) })
        cardMain.actions.addView(btnMainDownload, LinearLayout.LayoutParams(WRAP_CONTENT, u(29)))
        cardMain.actions.addView(btnMainCache, LinearLayout.LayoutParams(WRAP_CONTENT, u(29)).apply { leftMargin = u(5) })
        cardMain.actions.addView(btnMainCheck, LinearLayout.LayoutParams(WRAP_CONTENT, u(29)).apply { leftMargin = u(5) })
        btnMainCancel.visibility = GONE
        cardMain.actions.addView(btnMainCancel, LinearLayout.LayoutParams(WRAP_CONTENT, u(29)).apply { leftMargin = u(5) })

        cardPacks.actions.addView(btnPackManager, LinearLayout.LayoutParams(WRAP_CONTENT, u(29)))
        cardPacks.actions.addView(btnBranchSelect, LinearLayout.LayoutParams(WRAP_CONTENT, u(29)).apply { leftMargin = u(6) })
        cardNotice.actions.addView(btnReadNotice, LinearLayout.LayoutParams(WRAP_CONTENT, u(29)))
        cardEnv.actions.addView(btnOpenLogCard, LinearLayout.LayoutParams(WRAP_CONTENT, u(29)))
        cardEnv.actions.addView(btnAppearanceCard, LinearLayout.LayoutParams(WRAP_CONTENT, u(29)).apply { leftMargin = u(5) })

        if (compactPortrait) {
            listOf(cardMain, cardPacks, cardNotice, cardEnv).forEachIndexed { idx, card ->
                grid.addView(card.root, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { if (idx > 0) topMargin = u(8) })
            }
        } else {
            val top = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL }
            top.addView(cardMain.root, LinearLayout.LayoutParams(0, MATCH_PARENT, 1f))
            top.addView(cardPacks.root, LinearLayout.LayoutParams(0, MATCH_PARENT, 1f).apply { leftMargin = u(10) })
            val bottom = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL }
            bottom.addView(cardNotice.root, LinearLayout.LayoutParams(0, MATCH_PARENT, 1f))
            bottom.addView(cardEnv.root, LinearLayout.LayoutParams(0, MATCH_PARENT, 1f).apply { leftMargin = u(10) })
            grid.addView(top, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
            grid.addView(bottom, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f).apply { topMargin = u(10) })
        }
        return grid
    }

    private fun buildFooter(): LinearLayout {
        val bar = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.END or Gravity.CENTER_VERTICAL }
        configureFooterLink(footerTone, "切换纸色") { ModuleAppearance.toggleDayNight(context) }
        configureFooterLink(footerGuide, "启动指南") { showInfoDialog("启动指南", "1. 完成身份核验后可下载或应用主资源包。\n2. 点击「启动游戏」将放行主入口并由启动台接管补丁与大厅加载进度。\n3. 遇到官方账号或验证窗口时，启动台会自动暂让并在返回后恢复。") }
        configureFooterLink(footerAbout, "关于") { showInfoDialog("关于无尽纹理", "复古牛皮纸探险手账启动台 · 原生 C++ 统一控制面。") }
        bar.addView(footerTone)
        bar.addView(footerGuide, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { leftMargin = u(14) })
        bar.addView(footerAbout, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { leftMargin = u(14) })
        return bar
    }

    private fun applyPalette() {
        background = KraftSurface(context, KraftSurface.Role.DEEP, deckled = false, fillAlpha = 255, seed = 499)
        stageCard.background = KraftSurface(context, KraftSurface.Role.SHEET, deckled = true, fillAlpha = 254, seed = 503, strokeWidthDp = 1.2f)
        sealView.background = KraftKit.waxSeal(context); sealView.setTextColor(KraftKit.onVermilion(context))
        headerTitle.setTextColor(KraftKit.ink(context)); headerSub.setTextColor(KraftKit.inkMuted(context))
        toneButton.text = if (KraftKit.dark(context)) "日纸" else "夜纸"
        listOf(accountBadge, toneButton, headerLogButton, logButton, secondaryRightButton, btnMainCache, btnMainCheck,
            btnMainCancel, btnPackManager, btnBranchSelect, btnReadNotice, btnOpenLogCard, btnAppearanceCard).forEach {
            it.background = KraftKit.secondaryButton(context); it.setTextColor(KraftKit.ink(context))
        }
        if (hostLaunchActive) secondaryRightButton.setTextColor(KraftKit.vermilion(context))

        releaseBanner.background = KraftSurface(context, KraftSurface.Role.CARD, deckled = false, fillAlpha = 255, seed = 521, strokeWidthDp = 1.2f)
        releaseTag.background = GradientDrawable().apply { cornerRadius = u(3).toFloat(); setColor(KraftKit.vermilion(context)) }
        releaseTag.setTextColor(KraftKit.onVermilion(context))
        releaseTitle.setTextColor(KraftKit.ink(context)); releaseSubtitle.setTextColor(KraftKit.inkSecondary(context))

        checklistCard.background = GradientDrawable().apply {
            cornerRadius = u(6).toFloat(); setColor(KraftKit.slotColor(context)); setStroke(max(1, u(1)), KraftKit.softOutline(context))
        }
        checkAuth.setTextColor(KraftKit.mossOn(context)); checkMain.setTextColor(KraftKit.ink(context)); checkChannel.setTextColor(KraftKit.inkSecondary(context))

        listOf(modTile, gameTile).forEach { tile ->
            tile.root.background = GradientDrawable().apply {
                cornerRadius = u(5).toFloat(); setColor(KraftKit.cardColor(context)); setStroke(max(1, u(1)), KraftKit.softOutline(context))
            }
            tile.label.setTextColor(KraftKit.inkMuted(context)); tile.value.setTextColor(KraftKit.ink(context))
        }
        errorBanner.background = GradientDrawable().apply {
            cornerRadius = u(5).toFloat(); setColor(KraftKit.vermilionWash(context)); setStroke(max(1, u(1)), KraftKit.vermilion(context))
        }
        errorBanner.setTextColor(KraftKit.vermilion(context))

        listOf(primaryCta, btnMainDownload).forEach { it.background = KraftKit.primaryButton(context); it.setTextColor(KraftKit.onVermilion(context)) }
        listOf(cardMain, cardPacks, cardNotice, cardEnv).forEachIndexed { idx, card ->
            card.root.background = KraftSurface(context, KraftSurface.Role.CARD, deckled = false, fillAlpha = 255, seed = 531L + idx * 17L, strokeWidthDp = 1.1f)
            card.title.setTextColor(KraftKit.ink(context)); card.code.setTextColor(KraftKit.inkMuted(context))
            card.rule.setBackgroundColor(KraftSurface.divider(context)); card.body.setTextColor(KraftKit.inkSecondary(context))
            styleBadge(card)
        }
        listOf(footerTone, footerGuide, footerAbout).forEach { it.setTextColor(KraftKit.inkSecondary(context)) }
    }

    private fun createFeatureCard(heading: String, subCode: String, seed: Long): FeatureCard {
        val root = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL; setPadding(u(16), u(12), u(16), u(12))
            background = KraftSurface(context, KraftSurface.Role.CARD, deckled = false, fillAlpha = 255, seed = seed, strokeWidthDp = 1.1f)
        }
        val title = TextView(context).apply { text = heading; textSize = sp(13.5f); typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD); setSingleLine(true) }
        val code = TextView(context).apply { text = subCode; textSize = sp(8.5f); typeface = Typeface.MONOSPACE; setSingleLine(true) }
        val badge = TextView(context).apply {
            text = "--"; textSize = sp(10f); typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setPadding(u(8), u(3), u(8), u(3)); setSingleLine(true)
        }
        val top = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        val stack = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            addView(title); addView(code, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = u(1) })
        }
        top.addView(stack, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        top.addView(badge, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { leftMargin = u(8) })
        val rule = KraftKit.giltRule(context)
        val body = TextView(context).apply { textSize = sp(11.2f); maxLines = 4; ellipsize = TextUtils.TruncateAt.END; setLineSpacing(u(3).toFloat(), 1f) }
        val extra = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }
        val actions = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        root.addView(top, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        root.addView(rule, LinearLayout.LayoutParams(MATCH_PARENT, max(1, u(1))).apply { topMargin = u(7); bottomMargin = u(7) })
        root.addView(body, LinearLayout.LayoutParams(MATCH_PARENT, if (compactPortrait) WRAP_CONTENT else 0, if (compactPortrait) 0f else 1f))
        root.addView(extra, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        root.addView(actions, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = u(8) })
        return FeatureCard(root, title, code, badge, rule, body, extra, actions, KraftKit.brass(context))
    }

    private fun setCardBadge(card: FeatureCard, text: String, color: Int) {
        card.badge.text = text; card.badgeColor = color; styleBadge(card)
    }

    private fun styleBadge(card: FeatureCard) {
        card.badge.setTextColor(KraftKit.onVermilion(context))
        card.badge.background = GradientDrawable().apply { cornerRadius = u(4).toFloat(); setColor(card.badgeColor) }
    }

    private fun createVersionTile(labelText: String, initialValue: String): VersionTile {
        val root = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL; setPadding(u(14), u(8), u(14), u(8)) }
        val label = TextView(context).apply { text = labelText; textSize = sp(9.5f); setSingleLine(true) }
        val value = TextView(context).apply {
            text = initialValue; textSize = sp(12f); typeface = Typeface.create(Typeface.MONOSPACE, Typeface.BOLD)
            setSingleLine(true); ellipsize = TextUtils.TruncateAt.END
        }
        root.addView(label); root.addView(value, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = u(3) })
        return VersionTile(root, label, value)
    }

    private fun setVersionValue(tile: VersionTile, v: String) {
        tile.value.text = v
        tile.value.textSize = if (v.length >= 11) sp(10.5f) else sp(12f)
        tile.value.letterSpacing = if (v.length >= 11) -0.02f else 0f
    }

    private fun styleTopBtn(view: TextView, label: String, onClick: () -> Unit) {
        view.text = label; view.textSize = sp(11f); view.gravity = Gravity.CENTER; view.setSingleLine(true)
        view.typeface = Typeface.create("sans-serif-medium", Typeface.BOLD); view.setPadding(u(10), 0, u(10), 0)
        KraftKit.bindPressFeedback(view); view.setOnClickListener { onClick() }
    }

    private fun miniButton(label: String, primary: Boolean, onClick: () -> Unit): TextView = TextView(context).apply {
        text = label; textSize = sp(11f); gravity = Gravity.CENTER; setSingleLine(true); setPadding(u(10), 0, u(10), 0)
        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        background = if (primary) KraftKit.primaryButton(context) else KraftKit.secondaryButton(context)
        setTextColor(if (primary) KraftKit.onVermilion(context) else KraftKit.ink(context))
        KraftKit.bindPressFeedback(this); setOnClickListener { onClick() }
    }

    private fun configureFooterLink(view: TextView, label: String, onClick: () -> Unit) {
        view.text = label; view.textSize = sp(10.5f); view.setPadding(u(4), u(2), u(4), u(2)); view.setOnClickListener { onClick() }
    }

    private fun openAppearance() {
        (context as? Activity)?.let(ModuleAppearance::showSelector) ?: ModuleAppearance.toggleDayNight(context)
    }

    private fun showNoticeDialog() = showInfoDialog("系统公告", fullNoticeText)
    private fun showInfoDialog(title: String, body: String) { KraftDialog.message(context, title, body).show() }

    private fun phaseLabel(phase: String): String = when (phase) {
        "copying" -> "复制材质"; "downloading" -> "下载资源"; "verifying" -> "校验文件"
        "decoding" -> "解密归档"; "extracting" -> "解压部署"; "retrying" -> "重试连接"
        else -> phase
    }

    private fun u(dpValue: Int): Int = KraftKit.dp(context, dpValue * scaleFactor).coerceAtLeast(if (dpValue > 0) 1 else 0)
    private fun sp(value: Float): Float = (value * scaleFactor).coerceIn(8.5f, 22f)
}
