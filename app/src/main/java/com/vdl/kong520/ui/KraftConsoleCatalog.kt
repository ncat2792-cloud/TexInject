package com.vdl.kong520.ui

import android.content.Context
import android.graphics.Typeface
import android.text.TextUtils
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.edition.Edition
import com.vdl.kong520.feature.FeatureDescriptor
import com.vdl.kong520.feature.FeatureRegistry

internal data class KraftConsoleItem(
    val key: String,
    val title: String,
    val description: String,
    val descriptor: FeatureDescriptor? = null,
    val toggleable: Boolean = false,
    val dismissBeforeRun: Boolean = false,
    val run: () -> Unit
) {
    val configurable: Boolean get() = (descriptor?.settings?.length() ?: 0) > 0
}

internal data class KraftConsoleCategory(val tabLabel: String, val items: List<KraftConsoleItem>)
internal data class KraftDirectoryRow(val root: LinearLayout, val marker: View, val stamp: TextView?, val item: KraftConsoleItem)

internal object KraftConsoleCatalog {
    fun buildCategories(
        actions: KraftConsoleDialog.Actions,
        toggleFeature: (FeatureDescriptor) -> Unit
    ): List<KraftConsoleCategory> {
        val descriptors = FeatureRegistry.descriptors()
        val hud = mutableListOf(
            KraftConsoleItem("fps", "帧率显示", "显示或隐藏游戏内 FPS 信息", toggleable = true, run = actions.toggleFps),
            KraftConsoleItem("featureList", "功能列表", "在屏幕右上角显示已开启的功能名称", toggleable = true, run = actions.toggleFeatureList)
        )
        val visual = mutableListOf<KraftConsoleItem>()
        val assist = mutableListOf(
            KraftConsoleItem("tool:scripts", "本地脚本", "导入并运行 JavaScript 脚本", dismissBeforeRun = true, run = actions.openScripts),
            KraftConsoleItem("tool:chests", "箱子记忆库", "搜索当前存档亲自打开过的容器", dismissBeforeRun = true, run = actions.openChests),
            KraftConsoleItem("tool:chestPager", "打开分页箱子", "手动开箱后翻页、搜索、取货和整理", dismissBeforeRun = true, run = actions.openChestPager),
            KraftConsoleItem("tool:crafting", "合成备料清单", "拆解配方、扣除背包并关联当前存档箱子", dismissBeforeRun = true, run = actions.openChecklist)
        )
        val building = mutableListOf(
            KraftConsoleItem("tool:buildImport", "建筑导入", "从 files/netease/ 载入结构并自动施工", dismissBeforeRun = true, run = actions.openBuildImport),
            KraftConsoleItem("tool:pixelArt", "像素画导入", "将 files/netease/ 图片转为方块画与 IBuild", dismissBeforeRun = true, run = actions.openPixelArt),
            KraftConsoleItem("tool:buildExport", "建筑导出", "框选区域导出建筑文件至 files/netease/", dismissBeforeRun = true, run = actions.openBuildExport),
            KraftConsoleItem("tool:buildProjection", "建筑投影", "在世界中实时投影建筑并调整分层显示", dismissBeforeRun = true, run = actions.openBuildProjection),
            KraftConsoleItem("tool:music", "命令音乐", "从 files/netease/ 载入 MIDI 播放或导出命令布局", dismissBeforeRun = true, run = actions.openMusic)
        )
        val resources = mutableListOf(
            KraftConsoleItem("tool:loadMaterial", "加载材质", "选择并加载资源包内容", dismissBeforeRun = true, run = actions.loadMaterial),
            KraftConsoleItem("tool:extractMaterial", "解压材质", "解压已下载的资源包", run = actions.extractMaterial),
            KraftConsoleItem("tool:packManager", "资源包管理", "启用、停用和排列资源包", dismissBeforeRun = true, run = actions.openResourcePackManager),
            KraftConsoleItem("tool:reloadPacks", "热重载资源包", "在游戏中重新加载当前自有资源包", dismissBeforeRun = true, run = actions.reloadResourcePacks),
            KraftConsoleItem("tool:deleteEn", "清理冲突资源", "清理 EN 与动态冲突文件", run = actions.deleteEn)
        )
        if (Edition.supportsRemoteBranches) {
            resources += KraftConsoleItem("tool:selectBranch", "选择资源分支", "选择已授权的资源分支", dismissBeforeRun = true, run = actions.selectBranch)
        }
        for (feature in descriptors) {
            if (feature.id == "renderAppearance" || feature.id == "building") continue
            if (!feature.toggle && feature.settings.length() == 0) continue
            val overlayToggle = actions.toggleOverlay[feature.id]
            val item = KraftConsoleItem(
                key = feature.id,
                title = feature.title,
                description = if (feature.settings.length() > 0) "右页可直调 ${feature.settings.length()} 项参数，长按固定悬浮纸签"
                else "点按右侧印章切换开关，长按固定悬浮纸签",
                descriptor = feature,
                toggleable = feature.toggle,
                run = {
                    if (overlayToggle != null) overlayToggle()
                    else if (feature.toggle) toggleFeature(feature)
                }
            )
            when {
                feature.id in setOf("crosshairBlockInfo", "shulkerPreview", "itemInfoHud", "memoryAtlas",
                    "soundSubtitles", "soundCompass") || feature.category in setOf("HUD", "探索") -> hud += item
                feature.id in setOf("xray", "nightVision") || feature.category in setOf("视觉", "环境", "相机", "音频") &&
                    feature.id !in setOf("freeCam", "chunkGrid") -> visual += item
                feature.id in setOf("freeCam", "chunkGrid") || feature.category in setOf("自动化", "容器", "观察") -> assist += item
                feature.category == "建筑" -> building += item
                else -> resources += item
            }
        }
        hud += KraftConsoleItem("tool:atlas", "展开图志", "浏览地形、私人标记和旅行路线", dismissBeforeRun = true, run = actions.openAtlas)
        return listOf(
            KraftConsoleCategory("HUD", hud),
            KraftConsoleCategory("视觉", visual),
            KraftConsoleCategory("辅助", assist),
            KraftConsoleCategory("建筑", building),
            KraftConsoleCategory("资源", resources)
        )
    }

    fun createDirectoryRow(
        ui: Context,
        item: KraftConsoleItem,
        onSelect: () -> Unit,
        onAction: () -> Unit,
        onLongPress: () -> Unit
    ): KraftDirectoryRow {
        fun dp(v: Int) = KraftKit.dp(ui, v)
        val row = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            minimumHeight = dp(38)
            setPadding(0, dp(4), dp(3), dp(4))
            setOnClickListener { onSelect() }
            setOnLongClickListener { onLongPress(); true }
        }
        val marker = View(ui)
        row.addView(marker, LinearLayout.LayoutParams(dp(3), dp(24)).apply { marginEnd = dp(7) })
        val textCol = LinearLayout(ui).apply { orientation = LinearLayout.VERTICAL }
        val titleLine = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        titleLine.addView(TextView(ui).apply {
            text = item.title
            textSize = 12.5f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.ink(ui))
            maxLines = 1
            ellipsize = TextUtils.TruncateAt.END
        })
        if (item.configurable) {
            titleLine.addView(TextView(ui).apply {
                text = "可调"
                textSize = 8.5f
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                gravity = Gravity.CENTER
                setSingleLine(true)
                setPadding(dp(4), dp(1), dp(4), dp(1))
                setTextColor(KraftKit.vermilion(ui))
                background = KraftKit.badgeStamp(ui)
            }, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { marginStart = dp(5) })
        }
        textCol.addView(titleLine)
        textCol.addView(TextView(ui).apply {
            text = item.description
            textSize = 9.5f
            setTextColor(KraftKit.inkSecondary(ui))
            maxLines = 1
            ellipsize = TextUtils.TruncateAt.END
            setPadding(0, dp(1), 0, 0)
        })
        row.addView(textCol, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginEnd = dp(6) })

        val stamp = if (item.toggleable) {
            TextView(ui).apply {
                text = "○ 关闭"
                textSize = 10.5f
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                gravity = Gravity.CENTER
                setSingleLine(true)
                KraftKit.bindPressFeedback(this)
                setOnClickListener { onAction() }
                setOnLongClickListener { onLongPress(); true }
            }.also { row.addView(it, LinearLayout.LayoutParams(dp(58), dp(25))) }
        } else {
            TextView(ui).apply {
                text = if (item.configurable) "调参" else "打开"
                textSize = 10.5f
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                gravity = Gravity.CENTER
                setSingleLine(true)
                setTextColor(KraftKit.vermilion(ui))
                background = KraftKit.openStamp(ui)
                KraftKit.bindPressFeedback(this)
                setOnClickListener { onAction() }
                setOnLongClickListener { onLongPress(); true }
            }.also { row.addView(it, LinearLayout.LayoutParams(dp(50), dp(25))) }
        }
        return KraftDirectoryRow(row, marker, stamp, item)
    }
}
