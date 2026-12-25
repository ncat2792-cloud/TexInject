package com.vdl.kong520.ui

import android.app.Activity
import android.app.Dialog
import android.graphics.Bitmap
import android.graphics.Color
import android.graphics.drawable.ColorDrawable
import android.os.Handler
import android.os.Looper
import android.text.InputType
import android.view.Gravity
import android.view.SurfaceView
import android.view.Window
import android.view.WindowManager
import android.widget.CheckBox
import android.widget.EditText
import android.widget.LinearLayout
import com.vdl.kong520.bridge.ChestStore
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.nativeData
import com.vdl.kong520.feature.FeatureRegistry
import com.vdl.kong520.settings.SettingsStore
import org.json.JSONArray
import org.json.JSONObject
import java.util.concurrent.Executor
import kotlin.math.min

/** Dialog & native session coordinator driving ChestPagerBoard. */
internal class ChestPagerPanel(private val activity: Activity, private val worker: Executor) : Dialog(KraftScale.context(activity)) {
    private val d = KraftKit.dp(context, 1)
    private val main = Handler(Looper.getMainLooper())
    private val settings = SettingsStore.open(activity)
    private val icons by lazy { ItemIcons(activity.assets) }
    private var sortAll = settings.chestPager.all
    private var sortCross = settings.chestPager.cross
    private var iconRevision = -1L
    private var artwork = emptyMap<Pair<String, Int>, Bitmap>()
    private var searchDialog: ChestPagerSearch? = null
    private var subDialog: Dialog? = null

    private var session = "0"
    private var index = 0
    private var pageList = JSONArray()
    private var snapshot: JSONObject? = null
    private var selection: Pair<String, Int>? = null
    private var renderedKey: String? = null
    private var reading = false
    private var generation = 0
    private var ticket: String? = null
    private var closed = false
    private var autoRead = false
    private var featureEnabled = false
    private var gameSurface: SurfaceView? = null
    private val surfacePos = IntArray(2)
    private val modalWidthPx: Int
    private val modalHeightPx: Int
    private val board: ChestPagerBoard
    private val poll = Runnable { refresh() }

    init {
        requestWindowFeature(Window.FEATURE_NO_TITLE)
        setOwnerActivity(activity)
        val dm = context.resources.displayMetrics
        modalWidthPx = min(d * 940, (dm.widthPixels * 0.96f).toInt())
        modalHeightPx = min(d * 598, (dm.heightPixels * 0.92f).toInt())
        val sideBySide = modalWidthPx >= d * 530 && dm.widthPixels > dm.heightPixels
        board = ChestPagerBoard(context, modalWidthPx, modalHeightPx, sideBySide, object : ChestPagerBoard.Callbacks {
            override fun onSearch() = openSearch()
            override fun onSort() = openSortOptions()
            override fun onToggle() = command("toggle", JSONObject())
            override fun onClose() = dismiss()
            override fun onPrevPage() = switchPage(index - 1)
            override fun onNextPage() = switchPage(index + 1)
            override fun onPickPage() = openPagePicker()
            override fun onRefresh() { if (session != "0") command("select", arguments()) else refresh() }
            override fun onPreload() { if (session != "0") command("preload", arguments()) }
            override fun onCancelTask() {
                if (session == "0") return
                val current = ticket
                val args = if (current == null) arguments() else JSONObject().put("ticket", current)
                command("cancel", args)
            }
            override fun onSlotClick(area: String, slot: Int) = click(area, slot)
            override fun onSlotLongClick(area: String, slot: Int, count: Int) {
                if (area == "chest") fetch(slot, count)
            }
        })
        setContentView(board.root)
        board.root.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> syncNativeIcons() }
    }

    override fun onStart() {
        super.onStart()
        window?.apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND)
            setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_PAN)
            setLayout(modalWidthPx, modalHeightPx)
            setGravity(Gravity.CENTER)
        }
        main.post(poll)
    }

    override fun dismiss() {
        if (closed) return
        closed = true
        hideNativeIcons()
        searchDialog?.dismiss()
        subDialog?.dismiss()
        ++generation
        main.removeCallbacks(poll)
        val closingSession = session
        if (closingSession != "0") worker.execute {
            try { FeatureRegistry.action("chestPager", "close", JSONObject().put("session", closingSession)) }
            catch (error: NativeFailure) {
                if (error.code != "chest_session") throw error
            }
        }
        super.dismiss()
    }

    private fun arguments() = JSONObject().put("session", session).put("page", index)

    private fun switchPage(target: Int) {
        if (session == "0" || pageList.length() == 0) return
        index = ((target % pageList.length()) + pageList.length()) % pageList.length()
        selection = null
        renderedKey = null
        command("select", arguments())
    }

    private fun refresh() {
        if (!isShowing || reading) return
        reading = true
        val expected = generation
        val requestedPage = index
        val currentTicket = ticket
        worker.execute {
            try {
                val state = FeatureRegistry.query("chestPager")
                val listing = FeatureRegistry.action("chestPager", "pages")
                val token = state.getString("session")
                val pages = listing.getJSONArray("pages")
                val selected = if (requestedPage < pages.length()) requestedPage else 0
                val page = if (token == "0") null else FeatureRegistry.action("chestPager", "page",
                    JSONObject().put("session", token).put("index", selected))
                val rev = nativeData(Native.query("game", "reload")).optLong("iconRevision", 0)
                if (iconRevision >= 0 && rev != iconRevision) icons.invalidate()
                iconRevision = rev
                val images = prepare(page)
                val task = currentTicket?.let { FeatureRegistry.action("chestPager", "moveStatus", JSONObject().put("ticket", it)) }
                main.post {
                    reading = false
                    if (expected != generation || !isShowing) return@post
                    artwork = images
                    index = selected
                    show(state, listing, page, task)
                    main.postDelayed(poll, POLL_MS)
                }
            } catch (error: NativeFailure) {
                main.post {
                    reading = false
                    if (expected != generation || !isShowing) return@post
                    board.statusText.text = error.message ?: "读取失败"
                    main.postDelayed(poll, POLL_MS)
                }
            }
        }
    }

    private fun show(state: JSONObject, listing: JSONObject, page: JSONObject?, task: JSONObject?) {
        val current = state.getString("session")
        featureEnabled = state.getBoolean("enabled")
        board.toggleBtn.text = if (featureEnabled) "停用" else "开启"
        pageList = listing.getJSONArray("pages")
        if (session != current) { selection = null; ticket = null; autoRead = false; renderedKey = null }
        if (snapshot?.optString("revision") != page?.optString("revision")) selection = null
        session = current
        snapshot = page

        if (state.getBoolean("closing")) {
            board.stateBadge.text = "关闭中"
            board.statusText.text = "正在关闭箱子会话…"
            renderedKey = null
            hideNativeIcons()
            board.showEmpty("正在关闭箱子会话…", showEnable = false)
            return
        }
        if (current != "0" && state.getBoolean("discoveryComplete") && !autoRead && page?.optBoolean("ready") == true) {
            autoRead = true
            command("preload", arguments())
        }

        val count = pageList.length()
        board.stateBadge.text = when {
            !featureEnabled -> "未开启"
            current == "0" -> "待开箱"
            else -> "$count 箱"
        }
        updatePageHeader(count)
        board.statusText.text = when {
            !featureEnabled -> "分页箱子未开启 · 请点击开启"
            state.getString("error").isNotEmpty() -> state.getString("error")
            current == "0" -> "已开启 · 在游戏内打开箱子或陷阱箱即可建立分页会话"
            selection != null -> "已选中来源格，点击目标格即可搬运"
            task != null -> "${task.getString("state")} · 已确认 ${task.getInt("acknowledged")} 笔"
            else -> "共 $count 个箱子 · 点选搬运，长按箱子格快速取货"
        }

        if (!featureEnabled) {
            renderedKey = null
            hideNativeIcons()
            board.showEmpty("分页箱子当前未开启。\n开启后打开任意箱子即可自动聚合周边容器。", showEnable = true)
            return
        }
        if (current == "0" || page == null || !page.optBoolean("ready", false)) {
            renderedKey = null
            hideNativeIcons()
            val msg = if (current == "0") "请在游戏内打开任意箱子或陷阱箱，\n分页箱子将自动连接并扫描周边容器。"
            else "正在读取当前箱子内容…"
            board.showEmpty(msg, showEnable = false)
            return
        }

        val key = "$current:${page.optString("revision")}:$index:$selection:$iconRevision"
        if (key == renderedKey) {
            syncNativeIcons()
            return
        }
        renderedKey = key
        board.showGrids(
            chestSlots = page.getJSONArray("slots"),
            playerSlots = page.getJSONArray("playerSlots"),
            artwork = artwork,
            selection = selection,
            busy = state.optBoolean("busy", false)
        )
        board.root.post {
            syncNativeIcons()
            board.root.postOnAnimation { syncNativeIcons() }
        }
    }

    private fun hideNativeIcons() {
        board.applyNativeMask(intArrayOf(0, 0, 0))
        try {
            FeatureRegistry.action("chestPager", "presentIcons", JSONObject().put("session", "0"))
        } catch (_: NativeFailure) {
        }
    }

    private fun syncNativeIcons() {
        if (closed || !isShowing || session == "0" || searchDialog?.isShowing == true || subDialog?.isShowing == true) {
            hideNativeIcons()
            return
        }
        val surface = gameSurface?.takeIf { it.isShown && it.holder.surface.isValid }
            ?: findGameSurfaceView(activity.window.decorView).also { gameSurface = it } ?: return
        surface.getLocationOnScreen(surfacePos)
        val slots = board.collectIconSlots(surface, surfacePos)
        val args = JSONObject()
            .put("session", session)
            .put("page", index)
            .put("backdrop", KraftKit.slotColor(context).toLong() and 0xFFFFFFFFL)
            .put("slots", slots)
        val mask = try {
            val arr = FeatureRegistry.action("chestPager", "presentIcons", args).optJSONArray("mask")
            if (arr != null && arr.length() == 3) IntArray(3) { arr.optInt(it, 0) } else intArrayOf(0, 0, 0)
        } catch (_: NativeFailure) {
            intArrayOf(0, 0, 0)
        }
        board.applyNativeMask(mask)
    }

    private fun updatePageHeader(count: Int) {
        val hasPages = session != "0" && count > 0 && index in 0 until count
        board.prevBtn.isEnabled = hasPages && count > 1
        board.nextBtn.isEnabled = hasPages && count > 1
        board.prevBtn.alpha = if (board.prevBtn.isEnabled) 1f else 0.4f
        board.nextBtn.alpha = if (board.nextBtn.isEnabled) 1f else 0.4f
        if (!hasPages) {
            board.pageTitleBtn.text = if (!featureEnabled) "分页箱子未开启" else "等待打开箱子"
            return
        }
        val entry = pageList.getJSONObject(index)
        val at = entry.getJSONArray("position")
        val suffix = if (entry.optString("state") == "ready") "" else " · 读取中"
        board.pageTitleBtn.text = "${index + 1}/$count · 箱子 (${at.getInt(0)}, ${at.getInt(1)}, ${at.getInt(2)})$suffix"
    }

    private fun click(area: String, slot: Int) {
        val page = snapshot ?: return
        val source = selection
        if (source == null) {
            val arr = page.getJSONArray(if (area == "chest") "slots" else "playerSlots")
            if (!arr.isNull(slot)) {
                selection = area to slot
                renderedKey = null
                refresh()
            }
            return
        }
        selection = null
        renderedKey = null
        if (source == (area to slot)) {
            refresh()
            return
        }
        val row = page.getJSONArray(if (source.first == "chest") "slots" else "playerSlots").getJSONObject(source.second)
        quantity("搬运数量（${row.getString("name")}）", row.getInt("count")) { count ->
            val op = when {
                source.first == area -> "move"
                source.first == "chest" -> "take"
                else -> "put"
            }
            val args = JSONObject()
                .put("session", page.getString("session"))
                .put("page", page.getInt("index"))
                .put("revision", page.getString("revision"))
                .put("from", source.second)
                .put("to", slot)
                .put("count", count)
                .put("area", area)
            command(op, args)
        }
    }

    private fun fetch(slot: Int, count: Int) {
        val observed = snapshot ?: return
        quantity("快速取出数量", count) { requested ->
            command("fetch", JSONObject()
                .put("session", observed.getString("session"))
                .put("page", observed.getInt("index"))
                .put("slot", slot)
                .put("count", requested)
                .put("all", sortAll)
                .put("cross", false)
                .put("revision", observed.getString("revision")))
        }
    }

    private fun openPagePicker() {
        if (session == "0" || pageList.length() == 0) return
        val labels = Array(pageList.length()) { pos ->
            val entry = pageList.getJSONObject(pos)
            val at = entry.getJSONArray("position")
            val mark = if (pos == index) "✓ " else ""
            val stateLabel = if (entry.optString("state") == "ready") "已读" else entry.optString("state")
            "${mark}第 ${pos + 1} 页 · (${at.getInt(0)}, ${at.getInt(1)}, ${at.getInt(2)}) · $stateLabel"
        }
        subDialog?.dismiss()
        hideNativeIcons()
        subDialog = KraftDialog.items(context, "选择箱子页面", labels, onSelected = { pos ->
            index = pos
            selection = null
            renderedKey = null
            command("select", arguments())
        }).also { modal ->
            modal.setOnDismissListener { if (!closed) board.root.post { syncNativeIcons() } }
            modal.show()
        }
    }

    private fun openSortOptions() {
        if (session == "0") return
        val allCheck = CheckBox(context).apply {
            text = "整理全部已发现箱子"
            isChecked = sortAll
            setTextColor(KraftKit.ink(context))
            KraftKit.styleCheckBox(this)
        }
        val crossCheck = CheckBox(context).apply {
            text = "允许跨箱合并同类物品"
            isChecked = sortCross
            setTextColor(KraftKit.ink(context))
            KraftKit.styleCheckBox(this)
        }
        val body = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            addView(allCheck)
            addView(crossCheck)
        }
        subDialog?.dismiss()
        hideNativeIcons()
        subDialog = KraftDialog.build(
            context = context,
            title = "整理箱子",
            body = body,
            actions = listOf(
                KraftDialog.Action("取消", primary = false),
                KraftDialog.Action("立即整理", primary = true) { _, _ ->
                    sortAll = allCheck.isChecked
                    sortCross = crossCheck.isChecked
                    settings.saveChestPager(SettingsStore.ChestPager(sortAll, sortCross))
                    command("sort", arguments().put("all", sortAll).put("cross", sortCross))
                }
            )
        ).also { modal ->
            modal.setOnDismissListener { if (!closed) board.root.post { syncNativeIcons() } }
            modal.show()
        }
    }

    private fun openSearch() {
        if (session == "0" || searchDialog?.isShowing == true) return
        hideNativeIcons()
        searchDialog = ChestPagerSearch(activity, worker, session, { page ->
            index = page
            selection = null
            renderedKey = null
            command("select", arguments())
        }, { args ->
            quantity("取出数量", args.getInt("count")) { count ->
                command("fetch", args.put("count", count))
            }
        }).also { modal ->
            modal.setOnDismissListener { if (!closed) board.root.post { syncNativeIcons() } }
            modal.show()
        }
    }

    private fun quantity(title: String, count: Int, action: (Int) -> Unit) {
        val input = EditText(context).apply {
            inputType = InputType.TYPE_CLASS_NUMBER
            setText(count.toString())
            setSelection(text.length)
            setTextColor(KraftKit.ink(context))
            KraftKit.styleInput(this)
            setPadding(d * 10, d * 8, d * 10, d * 8)
        }
        subDialog?.dismiss()
        hideNativeIcons()
        subDialog = KraftDialog.build(
            context = context,
            title = title,
            body = input,
            actions = listOf(
                KraftDialog.Action("取消", primary = false),
                KraftDialog.Action("确定", primary = true, autoDismiss = false) { modal, _ ->
                    val number = input.text.toString().toIntOrNull()
                    if (number == null || number <= 0) KraftToast.rejectInput(activity, input, "请输入正整数")
                    else { modal.dismiss(); action(number) }
                }
            )
        ).also { modal ->
            modal.setOnDismissListener { if (!closed) board.root.post { syncNativeIcons() } }
            modal.show()
        }
    }

    private fun prepare(page: JSONObject?): Map<Pair<String, Int>, Bitmap> {
        val images = mutableMapOf<Pair<String, Int>, Bitmap>()
        if (page == null || !page.optBoolean("ready", false)) return images
        for (field in listOf("slots", "playerSlots")) {
            val slots = page.getJSONArray(field)
            for (pos in 0 until slots.length()) {
                val item = slots.optJSONObject(pos) ?: continue
                val id = item.getString("id")
                val aux = item.getInt("aux")
                item.put("name", ChestStore.itemName(id, aux))
                icons.get(id, aux)?.let { images[id to aux] = it }
            }
        }
        return images
    }

    private fun command(name: String, args: JSONObject) {
        val expected = generation
        worker.execute {
            try {
                val result = FeatureRegistry.action("chestPager", name, args)
                main.post {
                    if (expected != generation || !isShowing) return@post
                    if (result.has("ticket")) ticket = result.getString("ticket")
                    main.removeCallbacks(poll)
                    refresh()
                }
            } catch (error: NativeFailure) {
                main.post { if (expected == generation && isShowing) board.statusText.text = error.message ?: "执行失败" }
            }
        }
    }

    private companion object { const val POLL_MS = 350L }
}
