package com.vdl.kong520.ui

import android.app.Activity
import android.content.Context
import android.app.Dialog
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.graphics.drawable.GradientDrawable
import android.os.Handler
import android.os.Looper
import android.text.TextUtils
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.Window
import android.view.WindowManager
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.feature.FeatureDescriptor
import com.vdl.kong520.feature.FeatureRegistry
import com.vdl.kong520.feature.FeatureSettings
import java.util.concurrent.Executor
import kotlin.math.min

/**
 * Open Vintage Kraft Field Ledger (探险手账对开本) built-in console matching legacy NativeConsoleFallback layout.
 */
internal class KraftConsoleDialog(
    private val activity: Activity,
    private val worker: Executor,
    private val featureSettings: FeatureSettings,
    private val floatingChips: KraftFloatingChips,
    private val message: (String) -> Unit,
    private val actions: Actions
) {
    private val ui: Context = KraftScale.context(activity)
    data class Actions(
        val toggleFps: () -> Unit,
        val isFpsEnabled: () -> Boolean,
        val toggleFeatureList: () -> Unit,
        val isFeatureListEnabled: () -> Boolean,
        val openAtlas: () -> Unit,
        val openScripts: () -> Unit,
        val openChests: () -> Unit,
        val openChestPager: () -> Unit,
        val openChecklist: () -> Unit,
        val openBuildImport: () -> Unit,
        val openPixelArt: () -> Unit,
        val openBuildExport: () -> Unit,
        val openBuildProjection: () -> Unit,
        val openMusic: () -> Unit,
        val loadMaterial: () -> Unit,
        val extractMaterial: () -> Unit,
        val openResourcePackManager: () -> Unit,
        val reloadResourcePacks: () -> Unit,
        val deleteEn: () -> Unit,
        val selectBranch: () -> Unit,
        val selectAppearance: () -> Unit,
        val toggleOverlay: Map<String, () -> Unit>
    )

    private data class TabViews(val frame: FrameLayout, val label: TextView)

    private val main = Handler(Looper.getMainLooper())
    private val toggleStates = LinkedHashMap<String, Boolean>()
    private var dialog: Dialog? = null
    private var childDialog: Dialog? = null

    private companion object {
        const val BOOK_ASPECT_RATIO = 1.78f
        const val MAX_PANEL_WIDTH_RATIO = 0.88f
        const val MAX_PANEL_HEIGHT_RATIO = 0.90f
        const val INDEX_TAB_COLUMN_DP = 54
        var lastTab: String = "视觉"
        var lastItemKey: String? = null
    }

    fun isShowing(): Boolean = dialog?.isShowing == true

    fun dismiss() {
        childDialog?.dismiss()
        childDialog = null
        val current = dialog
        dialog = null
        if (current?.isShowing == true) current.dismiss()
    }

    private fun showChildDialog(child: Dialog) {
        childDialog?.dismiss()
        childDialog = child
        child.setOnDismissListener { if (childDialog === child) childDialog = null }
        child.show()
    }

    fun show(): Dialog {
        dismiss()
        val categories = KraftConsoleCatalog.buildCategories(actions, ::toggleFeature)
        var currentCategory = categories.find { it.tabLabel == lastTab } ?: categories.first()
        var selectedItem = currentCategory.items.find { it.key == lastItemKey } ?: currentCategory.items.first()

        val modal = Dialog(ui).apply {
            requestWindowFeature(Window.FEATURE_NO_TITLE)
            setCanceledOnTouchOutside(true)
        }
        val shell = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL
            clipChildren = false; clipToPadding = false
        }
        val leather = FrameLayout(ui).apply {
            val pad = dp(8); setPadding(pad, pad, pad, pad); clipChildren = false; clipToPadding = false
        }
        val spread = LinearLayout(ui).apply { orientation = LinearLayout.HORIZONTAL; isBaselineAligned = false }

        val directoryList = LinearLayout(ui).apply { orientation = LinearLayout.VERTICAL }
        val directoryScroll = KraftKit.scrollView(ui).apply {
            isFillViewport = true; isVerticalScrollBarEnabled = true; isScrollbarFadingEnabled = true
            isVerticalFadingEdgeEnabled = true; setFadingEdgeLength(dp(16)); overScrollMode = View.OVER_SCROLL_NEVER
            addView(directoryList, FrameLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        }
        val leftPage = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL; setPadding(dp(12), dp(8), dp(13), dp(8))
            addView(directoryScroll, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
        }
        val leftHost = FrameLayout(ui).apply {
            addView(leftPage, FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
            addView(KraftKit.gutterShadow(ui, shadowOnRight = true), FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
        }
        val rightPage = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL; setPadding(dp(13), dp(9), dp(12), dp(9))
        }
        val rightHost = FrameLayout(ui).apply {
            addView(rightPage, FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
            addView(KraftKit.gutterShadow(ui, shadowOnRight = false), FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
        }

        spread.addView(leftHost, LinearLayout.LayoutParams(0, MATCH_PARENT, 1.04f))
        spread.addView(KraftKit.stitchedSpine(ui), LinearLayout.LayoutParams(dp(9), MATCH_PARENT))
        spread.addView(rightHost, LinearLayout.LayoutParams(0, MATCH_PARENT, 0.96f))
        leather.addView(spread, FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
        shell.addView(leather, LinearLayout.LayoutParams(0, MATCH_PARENT, 1f))

        val tabsColumn = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL; gravity = Gravity.TOP or Gravity.START
            setPadding(0, dp(20), 0, dp(16)); clipChildren = false; clipToPadding = false
        }
        val tabsScroll = KraftKit.scrollView(ui).apply {
            isVerticalScrollBarEnabled = false; overScrollMode = View.OVER_SCROLL_NEVER
            clipChildren = false; clipToPadding = false
            addView(tabsColumn, FrameLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        }
        shell.addView(tabsScroll, LinearLayout.LayoutParams(dp(INDEX_TAB_COLUMN_DP), MATCH_PARENT))

        val rowViews = mutableListOf<KraftDirectoryRow>()
        val tabViews = LinkedHashMap<KraftConsoleCategory, TabViews>()
        var workbenchDot: View? = null
        var workbenchToken = 0
        var categoryToken = 0
        var lastDark: Boolean? = null

        fun styleDot(dot: View, enabled: Boolean) {
            dot.background = GradientDrawable().apply {
                shape = GradientDrawable.OVAL
                setColor(if (enabled) KraftKit.mossOn(ui) else Color.TRANSPARENT)
                setStroke(dp(1).coerceAtLeast(1), if (enabled) KraftKit.ink(ui) else KraftKit.outline(ui))
            }
        }

        fun refreshStamps() {
            for (row in rowViews) {
                val stamp = row.stamp ?: continue
                if (!row.item.toggleable) continue
                val enabled = toggleStates[row.item.key] == true
                stamp.text = if (enabled) "● 开启" else "○ 关闭"
                stamp.background = KraftKit.stampButton(ui, enabled)
                stamp.setTextColor(if (enabled) KraftKit.onMoss() else KraftKit.inkSecondary(ui))
            }
            if (selectedItem.toggleable) workbenchDot?.let { styleDot(it, toggleStates[selectedItem.key] == true) }
        }

        fun updateSelection() {
            val wash = KraftKit.vermilionWash(ui)
            for (row in rowViews) {
                val selected = row.item.key == selectedItem.key
                row.marker.setBackgroundColor(if (selected) KraftKit.vermilion(ui) else Color.TRANSPARENT)
                row.root.setBackgroundColor(if (selected) wash else Color.TRANSPARENT)
            }
        }

        fun updateTabs() {
            for ((category, pair) in tabViews) {
                val active = category == currentCategory
                val lp = pair.frame.layoutParams as LinearLayout.LayoutParams
                lp.width = dp(if (active) INDEX_TAB_COLUMN_DP else INDEX_TAB_COLUMN_DP - 6)
                lp.leftMargin = dp(if (active) -2 else -5)
                pair.frame.layoutParams = lp
                pair.frame.background = KraftKit.indexTab(ui, active, 811L + category.tabLabel.hashCode())
                pair.label.setTextColor(if (active) KraftKit.vermilion(ui) else KraftKit.ink(ui))
                pair.label.background = if (active) KraftKit.tabStampFrame(ui) else null
            }
        }

        lateinit var renderWorkbench: () -> Unit

        fun triggerItem(item: KraftConsoleItem, fromFloating: Boolean) {
            if (!fromFloating && item.dismissBeforeRun) modal.dismiss()
            item.run()
            if (item.toggleable) {
                main.postDelayed({
                    queryToggleStates(listOf(item)) {
                        refreshStamps()
                        floatingChips.updateState(item.key, toggleStates[item.key] == true)
                    }
                }, 180L)
            }
        }

        fun togglePin(item: KraftConsoleItem) {
            floatingChips.togglePin(
                key = item.key, title = item.title, toggleable = item.toggleable,
                enabled = toggleStates[item.key] == true,
                onTrigger = { triggerItem(item, fromFloating = true) }
            )
            if (isShowing() && selectedItem.key == item.key) renderWorkbench()
        }

        renderWorkbench = {
            val item = selectedItem
            val token = ++workbenchToken
            rightPage.removeAllViews()
            workbenchDot = null

            val headerRow = LinearLayout(ui).apply {
                orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL; setPadding(0, 0, 0, dp(6))
            }
            if (item.toggleable) {
                val dot = View(ui).also { styleDot(it, toggleStates[item.key] == true) }
                workbenchDot = dot
                headerRow.addView(dot, LinearLayout.LayoutParams(dp(8), dp(8)).apply { marginEnd = dp(6) })
            }
            headerRow.addView(TextView(ui).apply {
                text = item.title; textSize = 15.5f; typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
                setTextColor(KraftKit.ink(ui)); maxLines = 1; ellipsize = TextUtils.TruncateAt.END
            }, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginEnd = dp(6) })
            headerRow.addView(headerIconBtn("纸色", 10.5f, dp(7)) { actions.selectAppearance() },
                LinearLayout.LayoutParams(WRAP_CONTENT, dp(25)))
            headerRow.addView(headerIconBtn("×", 16f, 0) { modal.dismiss() },
                LinearLayout.LayoutParams(dp(25), dp(25)).apply { marginStart = dp(4) })
            rightPage.addView(headerRow)
            rightPage.addView(View(ui).apply { setBackgroundColor(KraftSurface.divider(ui)) },
                LinearLayout.LayoutParams(MATCH_PARENT, dp(1).coerceAtLeast(1)))

            val body = LinearLayout(ui).apply { orientation = LinearLayout.VERTICAL; setPadding(0, dp(8), 0, dp(8)) }
            val bodyScroll = KraftKit.scrollView(ui).apply {
                isFillViewport = true; isVerticalScrollBarEnabled = true; isScrollbarFadingEnabled = true
                isVerticalFadingEdgeEnabled = true; setFadingEdgeLength(dp(16)); overScrollMode = View.OVER_SCROLL_NEVER
                addView(body, FrameLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
            }
            rightPage.addView(bodyScroll, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
            rightPage.addView(View(ui).apply { setBackgroundColor(KraftSurface.divider(ui)); alpha = 0.7f },
                LinearLayout.LayoutParams(MATCH_PARENT, dp(1).coerceAtLeast(1)))
            val footer = LinearLayout(ui).apply {
                orientation = LinearLayout.HORIZONTAL; gravity = Gravity.END or Gravity.CENTER_VERTICAL; setPadding(0, dp(8), 0, 0)
            }
            rightPage.addView(footer, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))

            val pinned = floatingChips.isPinned(item.key)
            footer.addView(footerButton(if (pinned) "移除悬浮纸签" else "固定悬浮纸签", primary = false) { togglePin(item) })

            val descriptor = item.descriptor
            if (descriptor != null && item.configurable) {
                val loading = TextView(ui).apply { text = "正在读取当前参数…"; textSize = 11.5f; setTextColor(KraftKit.inkMuted(ui)) }
                body.addView(loading)
                worker.execute {
                    try {
                        val status = FeatureRegistry.query(descriptor.id)
                        if (status.has("enabled")) toggleStates[item.key] = status.getBoolean("enabled")
                        main.post {
                            if (token != workbenchToken || !modal.isShowing) return@post
                            refreshStamps()
                            floatingChips.updateState(item.key, toggleStates[item.key] == true)
                            body.removeView(loading)
                            val binding = featureSettings.bindInline(body, descriptor, status, ::showChildDialog) {
                                queryToggleStates(listOf(item)) {
                                    refreshStamps()
                                    floatingChips.updateState(item.key, toggleStates[item.key] == true)
                                }
                            }
                            addTipBox(body, "手账批注", "应用参数不会改变当前开关状态；长按左页条目或点击左下按钮可固定悬浮纸签。")
                            binding.reset?.let { resetFn ->
                                footer.addView(footerButton("恢复默认", primary = false) { btn -> resetFn(btn) },
                                    LinearLayout.LayoutParams(WRAP_CONTENT, dp(32)).apply { marginStart = dp(6) })
                            }
                            footer.addView(footerButton("盖章应用", primary = true) { btn -> binding.apply(btn) },
                                LinearLayout.LayoutParams(WRAP_CONTENT, dp(32)).apply { marginStart = dp(6) })
                        }
                    } catch (error: NativeFailure) {
                        main.post {
                            if (token == workbenchToken && modal.isShowing) {
                                loading.text = error.message ?: "无法读取当前功能状态"
                                loading.setTextColor(KraftKit.vermilion(ui))
                            }
                        }
                    }
                }
            } else {
                body.addView(TextView(ui).apply {
                    text = item.description; textSize = 12.5f; setTextColor(KraftKit.ink(ui))
                    setLineSpacing(dp(3).toFloat(), 1f)
                })
                val tip = (if (item.toggleable) "• 可直接点击左页印章或右下角按钮切换开关。\n" else "• 点击右下角按钮即可进入该工具面板。\n") +
                    if (pinned) "• 已在屏幕固定独立悬浮纸签，长按可拖动或点击左下按钮移除。"
                    else "• 长按左页条目或点击左下按钮，可在画面固定独立手撕纸签快捷入口。"
                addTipBox(body, "手账批注", tip)
                footer.addView(footerButton(if (item.toggleable) "切换开关" else "立即打开", primary = true) {
                    triggerItem(item, fromFloating = false)
                }, LinearLayout.LayoutParams(WRAP_CONTENT, dp(32)).apply { marginStart = dp(8) })
            }
        }

        fun renderCategory(category: KraftConsoleCategory) {
            currentCategory = category
            lastTab = category.tabLabel
            if (category.items.none { it.key == selectedItem.key }) selectedItem = category.items.first()
            lastItemKey = selectedItem.key
            val catToken = ++categoryToken

            directoryList.removeAllViews()
            rowViews.clear()
            category.items.forEachIndexed { idx, item ->
                val row = KraftConsoleCatalog.createDirectoryRow(
                    ui = ui, item = item,
                    onSelect = { selectedItem = item; lastItemKey = item.key; updateSelection(); renderWorkbench() },
                    onAction = {
                        selectedItem = item
                        lastItemKey = item.key
                        updateSelection()
                        if (!item.toggleable && item.configurable) renderWorkbench()
                        else triggerItem(item, false)
                    },
                    onLongPress = { togglePin(item) }
                )
                rowViews += row
                directoryList.addView(row.root, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
                if (idx < category.items.lastIndex) {
                    directoryList.addView(View(ui).apply { setBackgroundColor(KraftSurface.divider(ui)); alpha = 0.55f },
                        LinearLayout.LayoutParams(MATCH_PARENT, dp(1).coerceAtLeast(1)))
                }
            }
            directoryScroll.scrollTo(0, 0)
            updateSelection(); updateTabs(); refreshStamps(); renderWorkbench()

            val toggleable = category.items.filter { it.toggleable }
            if (toggleable.isNotEmpty()) {
                queryToggleStates(toggleable) {
                    if (catToken == categoryToken && isShowing()) {
                        refreshStamps()
                        for (it in toggleable) floatingChips.updateState(it.key, toggleStates[it.key] == true)
                    }
                }
            }
        }

        categories.forEachIndexed { idx, category ->
            val label = TextView(ui).apply {
                text = category.tabLabel; textSize = 11.5f; gravity = Gravity.CENTER; setSingleLine(true)
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD); setPadding(dp(5), dp(3), dp(5), dp(3))
            }
            val frame = FrameLayout(ui).apply {
                setPadding(dp(5), dp(5), dp(5), dp(5)); isClickable = true; isFocusable = true
                addView(label, FrameLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT, Gravity.CENTER))
                KraftKit.bindPressFeedback(this); setOnClickListener { renderCategory(category) }
            }
            tabsColumn.addView(frame, LinearLayout.LayoutParams(dp(INDEX_TAB_COLUMN_DP), dp(40)).apply {
                if (idx < categories.lastIndex) bottomMargin = dp(7)
            })
            tabViews[category] = TabViews(frame, label)
        }

        ModuleAppearance.observe(shell) {
            val darkNow = KraftKit.dark(ui)
            val changed = lastDark != null && lastDark != darkNow
            lastDark = darkNow
            leather.background = KraftKit.leatherCover(ui)
            spread.background = KraftSurface(ui, KraftSurface.Role.SHEET, deckled = true, fillAlpha = 252, seed = 77)
            updateSelection(); updateTabs(); refreshStamps()
            if (changed) renderWorkbench()
        }

        renderCategory(currentCategory)
        modal.setContentView(shell)
        modal.setOnDismissListener { if (dialog === modal) dialog = null }
        modal.show()
        modal.window?.apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            setDimAmount(0.36f)
            addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND)
            setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_PAN)
            val dm = ui.resources.displayMetrics
            val maxW = (dm.widthPixels * MAX_PANEL_WIDTH_RATIO).toInt()
            val maxH = (dm.heightPixels * MAX_PANEL_HEIGHT_RATIO).toInt()
            val width = min(maxW, (maxH * BOOK_ASPECT_RATIO).toInt())
            val height = min(maxH, (width / BOOK_ASPECT_RATIO).toInt())
            setLayout(width, height)
            setGravity(Gravity.CENTER)
        }
        dialog = modal
        return modal
    }

    private fun headerIconBtn(label: String, sizeSp: Float, padH: Int, onClick: () -> Unit): TextView = TextView(ui).apply {
        text = label; textSize = sizeSp; typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        gravity = Gravity.CENTER; setSingleLine(true); setPadding(padH, 0, padH, 0)
        setTextColor(KraftKit.ink(ui)); background = KraftKit.secondaryButton(ui)
        KraftKit.bindPressFeedback(this); setOnClickListener { onClick() }
    }

    private fun footerButton(text: String, primary: Boolean, onClick: (TextView) -> Unit): TextView = TextView(ui).apply {
        this.text = text; textSize = 11.5f; typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        gravity = Gravity.CENTER; minWidth = dp(68); setPadding(dp(12), 0, dp(12), 0)
        layoutParams = LinearLayout.LayoutParams(WRAP_CONTENT, dp(32))
        setTextColor(if (primary) KraftKit.onVermilion(ui) else KraftKit.ink(ui))
        background = if (primary) KraftKit.primaryButton(ui) else KraftKit.secondaryButton(ui)
        KraftKit.bindPressFeedback(this); setOnClickListener { onClick(this) }
    }

    private fun addTipBox(parent: LinearLayout, heading: String, text: String) {
        val box = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL; setPadding(dp(11), dp(9), dp(11), dp(9)); background = KraftKit.noteCard(ui)
        }
        box.addView(TextView(ui).apply {
            this.text = heading; textSize = 11f; typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.vermilion(ui))
        })
        box.addView(TextView(ui).apply {
            this.text = text; textSize = 10.5f; setTextColor(KraftKit.inkSecondary(ui))
            setPadding(0, dp(3), 0, 0); setLineSpacing(dp(2).toFloat(), 1f)
        })
        parent.addView(box, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = dp(10) })
    }

    private fun toggleFeature(feature: FeatureDescriptor) {
        worker.execute {
            val failure = try {
                val state = FeatureRegistry.toggle(feature.id)
                toggleStates[feature.id] = state.optBoolean("enabled", false)
                null
            } catch (error: NativeFailure) { error.message ?: "切换失败" }
            main.post {
                floatingChips.updateState(feature.id, toggleStates[feature.id] == true)
                if (failure != null) message(failure)
            }
        }
    }

    private fun queryToggleStates(items: List<KraftConsoleItem>, onDone: () -> Unit) {
        val localFps = if (items.any { it.key == "fps" }) actions.isFpsEnabled() else null
        val localFeatureList = if (items.any { it.key == "featureList" }) actions.isFeatureListEnabled() else null
        worker.execute {
            val results = LinkedHashMap<String, Boolean>()
            if (localFps != null) results["fps"] = localFps
            if (localFeatureList != null) results["featureList"] = localFeatureList
            for (item in items) {
                val id = item.descriptor?.id ?: continue
                try {
                    val status = FeatureRegistry.query(id)
                    if (status.has("enabled")) results[item.key] = status.getBoolean("enabled")
                } catch (_: NativeFailure) {}
            }
            main.post { toggleStates.putAll(results); onDone() }
        }
    }

    private fun dp(value: Int): Int = KraftKit.dp(ui, value)
}
