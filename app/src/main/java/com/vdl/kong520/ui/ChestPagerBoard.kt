package com.vdl.kong520.ui

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.text.TextUtils
import android.view.Gravity
import android.view.SurfaceView
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.FrameLayout
import android.widget.GridLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import org.json.JSONArray
import kotlin.math.min

/** Zero-scroll side-by-side vintage kraft board for Chest Pager matching legacy ChestPagerBoardView. */
internal class ChestPagerBoard(
    private val context: Context,
    private val modalWidthPx: Int,
    private val modalHeightPx: Int,
    private val sideBySide: Boolean,
    private val callbacks: Callbacks
) {
    interface Callbacks {
        fun onSearch()
        fun onSort()
        fun onToggle()
        fun onClose()
        fun onPrevPage()
        fun onNextPage()
        fun onPickPage()
        fun onRefresh()
        fun onPreload()
        fun onCancelTask()
        fun onSlotClick(area: String, slot: Int)
        fun onSlotLongClick(area: String, slot: Int, count: Int)
    }

    private val d = KraftKit.dp(context, 1)

    val stateBadge = TextView(context).apply {
        text = "连接中"
        textSize = 10f
        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        setTextColor(KraftKit.vermilion(context))
        background = KraftKit.badgeStamp(context)
        setPadding(d * 6, d * 2, d * 6, d * 2)
        setSingleLine(true)
    }
    val toggleBtn = headerButton("停用") { callbacks.onToggle() }
    val prevBtn = navButton("‹") { callbacks.onPrevPage() }
    val nextBtn = navButton("›") { callbacks.onNextPage() }
    val pageTitleBtn = TextView(context).apply {
        text = "0/0 · 等待箱子"
        textSize = 12f
        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        gravity = Gravity.CENTER
        setSingleLine(true)
        ellipsize = TextUtils.TruncateAt.END
        setTextColor(KraftKit.ink(context))
        background = KraftKit.secondaryButton(context)
        setPadding(d * 8, 0, d * 8, 0)
        KraftKit.bindPressFeedback(this)
        setOnClickListener { callbacks.onPickPage() }
    }
    val playerTitle = TextView(context).apply {
        text = "玩家背包"
        textSize = 12.5f
        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        gravity = Gravity.CENTER_VERTICAL
        setTextColor(KraftKit.ink(context))
    }
    val statusText = TextView(context).apply {
        text = "等待连接分页箱子"
        textSize = 11.5f
        maxLines = 1
        ellipsize = TextUtils.TruncateAt.END
        setTextColor(KraftKit.inkSecondary(context))
    }

    private val chestGrid = GridLayout(context).apply { columnCount = 9 }
    private val mainInvGrid = GridLayout(context).apply { columnCount = 9 }
    private val hotbarGrid = GridLayout(context).apply { columnCount = 9 }
    private class SlotEntry(val icon: ImageView, val fallback: TextView?, val bitmap: Bitmap?) {
        var nativeAperture = false
    }
    private val slotEntries = LinkedHashMap<Int, SlotEntry>()
    private val viewPos = IntArray(2)
    private val viewportPos = IntArray(2)
    private val chestPlaceholderText = TextView(context).apply {
        text = "正在读取分页箱子状态…"
        textSize = 12.5f
        gravity = Gravity.CENTER
        setTextColor(KraftKit.inkSecondary(context))
        setLineSpacing(d * 3f, 1f)
    }
    private val enablePlaceholderBtn = KraftDialog.button(context, "开启分页箱子", primary = true) {
        callbacks.onToggle()
    }.apply { visibility = View.GONE }
    private val chestPlaceholder = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        gravity = Gravity.CENTER
        setPadding(d * 14, d * 16, d * 14, d * 16)
        addView(chestPlaceholderText)
        addView(enablePlaceholderBtn, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { topMargin = d * 10 })
    }
    private val playerPlaceholder = TextView(context).apply {
        text = "打开箱子后自动同步背包"
        textSize = 12f
        gravity = Gravity.CENTER
        setTextColor(KraftKit.inkMuted(context))
    }
    private val playerGridsWrap = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        gravity = Gravity.CENTER_HORIZONTAL
        visibility = View.GONE
        addView(mainInvGrid, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
        addView(TextView(context).apply {
            text = "快捷栏"
            textSize = 10.5f
            setTextColor(KraftKit.inkMuted(context))
            setPadding(0, d * 5, 0, d * 3)
        }, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        addView(hotbarGrid, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
    }

    val root: LinearLayout = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        setLayerType(View.LAYER_TYPE_HARDWARE, null)
        background = KraftKit.modalSurface(context, seed = 347L)
        setPadding(d * 14, d * 10, d * 14, d * 10)
        addView(buildHeader(), LinearLayout.LayoutParams(MATCH_PARENT, d * 38))
        addView(KraftKit.giltRule(context), LinearLayout.LayoutParams(MATCH_PARENT, d.coerceAtLeast(1)).apply {
            topMargin = d * 5
            bottomMargin = d * 7
        })
        val chestPane = buildChestPane()
        val playerPane = buildPlayerPane()
        if (sideBySide) {
            val body = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                isBaselineAligned = false
                addView(chestPane, LinearLayout.LayoutParams(0, MATCH_PARENT, 1f))
                addView(playerPane, LinearLayout.LayoutParams(0, MATCH_PARENT, 1f).apply { marginStart = d * 10 })
            }
            addView(body, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
        } else {
            val stacked = LinearLayout(context).apply {
                orientation = LinearLayout.VERTICAL
                addView(chestPane, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
                addView(playerPane, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = d * 8 })
            }
            addView(KraftKit.scrollView(context).apply { addView(stacked) }, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))
        }
        addView(View(context).apply { setBackgroundColor(KraftSurface.divider(context)); alpha = 0.65f },
            LinearLayout.LayoutParams(MATCH_PARENT, d.coerceAtLeast(1)).apply { topMargin = d * 7; bottomMargin = d * 6 })
        addView(buildFooter(), LinearLayout.LayoutParams(MATCH_PARENT, d * 34))
    }

    fun showEmpty(messageText: String, showEnable: Boolean) {
        slotEntries.clear()
        chestGrid.visibility = View.GONE
        chestPlaceholder.visibility = View.VISIBLE
        chestPlaceholderText.text = messageText
        enablePlaceholderBtn.visibility = if (showEnable) View.VISIBLE else View.GONE
        playerGridsWrap.visibility = View.GONE
        playerPlaceholder.visibility = View.VISIBLE
        playerTitle.text = "玩家背包"
    }

    fun showGrids(
        chestSlots: JSONArray,
        playerSlots: JSONArray,
        artwork: Map<Pair<String, Int>, Bitmap>,
        selection: Pair<String, Int>?,
        busy: Boolean
    ) {
        slotEntries.clear()
        chestPlaceholder.visibility = View.GONE
        chestGrid.visibility = View.VISIBLE
        playerPlaceholder.visibility = View.GONE
        playerGridsWrap.visibility = View.VISIBLE
        playerTitle.text = if (busy) "玩家背包 · 同步中" else "玩家背包"

        val chestRows = if (chestSlots.length() > 27) 6 else 3
        val slotPx = computeSlotSize(chestRows)
        renderSlots(chestGrid, chestSlots, 0 until chestSlots.length(), "chest", slotPx, hotbar = false, artwork, selection)
        renderSlots(mainInvGrid, playerSlots, 9 until min(36, playerSlots.length()), "inventory", slotPx, hotbar = false, artwork, selection)
        renderSlots(hotbarGrid, playerSlots, 0 until min(9, playerSlots.length()), "inventory", slotPx, hotbar = true, artwork, selection)
    }

    fun collectIconSlots(surface: SurfaceView, surfacePos: IntArray): JSONArray {
        val list = JSONArray()
        for ((code, entry) in slotEntries) {
            val rect = normalizedToSurface(entry.icon, surface, root, surfacePos, viewPos, viewportPos) ?: continue
            list.put(JSONArray().apply {
                put(code)
                put(rect.x.toDouble())
                put(rect.y.toDouble())
                put(rect.width.toDouble())
                put(rect.height.toDouble())
            })
        }
        return list
    }

    fun applyNativeMask(mask: IntArray) {
        for ((code, entry) in slotEntries) {
            val drawn = code in 0 until 90 && mask.size == 3 &&
                (mask[code ushr 5] and (1 shl (code and 31))) != 0
            if (drawn == entry.nativeAperture) continue
            entry.nativeAperture = drawn
            if (drawn) {
                entry.icon.setImageDrawable(NativeItemAperture())
                entry.fallback?.visibility = View.GONE
            } else {
                entry.icon.setImageBitmap(entry.bitmap)
                entry.fallback?.visibility = if (entry.bitmap == null) View.VISIBLE else View.GONE
            }
        }
    }

    private fun buildHeader(): LinearLayout = LinearLayout(context).apply {
        orientation = LinearLayout.HORIZONTAL
        gravity = Gravity.CENTER_VERTICAL
        addView(TextView(context).apply {
            text = "分页箱子"
            textSize = 17f
            typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
            setTextColor(KraftKit.ink(context))
            setSingleLine(true)
        })
        addView(stateBadge, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { marginStart = d * 8 })
        addView(View(context), LinearLayout.LayoutParams(0, 1, 1f))
        val closeBtn = TextView(context).apply {
            text = "×"
            textSize = 17f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            gravity = Gravity.CENTER
            setTextColor(KraftKit.ink(context))
            background = KraftKit.secondaryButton(context)
            KraftKit.bindPressFeedback(this)
            setOnClickListener { callbacks.onClose() }
        }
        listOf(headerButton("搜索") { callbacks.onSearch() }, headerButton("整理") { callbacks.onSort() }, toggleBtn)
            .forEachIndexed { idx, btn ->
                addView(btn, LinearLayout.LayoutParams(WRAP_CONTENT, d * 30).apply { if (idx > 0) marginStart = d * 5 })
            }
        addView(closeBtn, LinearLayout.LayoutParams(d * 30, d * 30).apply { marginStart = d * 6 })
    }

    private fun buildChestPane(): LinearLayout {
        val navBar = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            addView(prevBtn, LinearLayout.LayoutParams(d * 32, d * 30))
            addView(pageTitleBtn, LinearLayout.LayoutParams(0, d * 30, 1f).apply { marginStart = d * 4; marginEnd = d * 4 })
            addView(nextBtn, LinearLayout.LayoutParams(d * 32, d * 30))
            addView(navButton("↻") { callbacks.onRefresh() }, LinearLayout.LayoutParams(d * 32, d * 30).apply { marginStart = d * 4 })
        }
        val body = FrameLayout(context).apply {
            addView(chestGrid, FrameLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT, Gravity.CENTER))
            addView(chestPlaceholder, FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
        }
        return paneContainer(359L).apply {
            addView(navBar, LinearLayout.LayoutParams(MATCH_PARENT, d * 34))
            addView(body, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f).apply { topMargin = d * 6 })
        }
    }

    private fun buildPlayerPane(): LinearLayout {
        val body = FrameLayout(context).apply {
            addView(playerGridsWrap, FrameLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT, Gravity.CENTER))
            addView(playerPlaceholder, FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
        }
        return paneContainer(367L).apply {
            addView(playerTitle, LinearLayout.LayoutParams(MATCH_PARENT, d * 34))
            addView(body, LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f).apply { topMargin = d * 6 })
        }
    }

    private fun buildFooter(): LinearLayout = LinearLayout(context).apply {
        orientation = LinearLayout.HORIZONTAL
        gravity = Gravity.CENTER_VERTICAL
        addView(statusText, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginEnd = d * 8 })
        addView(headerButton("预读") { callbacks.onPreload() }, LinearLayout.LayoutParams(WRAP_CONTENT, d * 30))
        addView(headerButton("取消") { callbacks.onCancelTask() },
            LinearLayout.LayoutParams(WRAP_CONTENT, d * 30).apply { marginStart = d * 5 })
    }

    private fun paneContainer(seed: Long): LinearLayout = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        background = KraftSurface(context, KraftSurface.Role.CARD, deckled = false, fillAlpha = 250, seed = seed,
            cornerRadiusDp = 3f, strokeColor = KraftKit.softOutline(context), strokeWidthDp = 0.9f)
        setPadding(d * 8, d * 6, d * 8, d * 8)
    }

    private fun headerButton(label: String, action: () -> Unit): TextView = TextView(context).apply {
        text = label
        textSize = 11.5f
        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        gravity = Gravity.CENTER
        setSingleLine(true)
        setTextColor(KraftKit.ink(context))
        background = KraftKit.secondaryButton(context)
        setPadding(d * 10, 0, d * 10, 0)
        KraftKit.bindPressFeedback(this)
        setOnClickListener { action() }
    }

    private fun navButton(symbol: String, action: () -> Unit): TextView = TextView(context).apply {
        text = symbol
        textSize = 15f
        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        gravity = Gravity.CENTER
        setTextColor(KraftKit.ink(context))
        background = KraftKit.secondaryButton(context)
        KraftKit.bindPressFeedback(this)
        setOnClickListener { action() }
    }

    private fun computeSlotSize(chestRows: Int): Int {
        val gap = d * 3
        val paneWidth = if (sideBySide) (modalWidthPx - d * 38) / 2 - d * 18 else modalWidthPx - d * 46
        val byWidth = (paneWidth - gap * 8) / 9
        if (!sideBySide) return byWidth.coerceIn(d * 26, d * 42)
        val paneHeight = modalHeightPx - d * 150
        val byHeight = (paneHeight - gap * (chestRows - 1)) / chestRows
        return min(byWidth, byHeight).coerceIn(d * 24, d * 44)
    }

    private fun renderSlots(
        grid: GridLayout,
        slots: JSONArray,
        range: IntRange,
        area: String,
        slotPx: Int,
        hotbar: Boolean,
        artwork: Map<Pair<String, Int>, Bitmap>,
        selection: Pair<String, Int>?
    ) {
        grid.removeAllViews()
        val gap = d * 3
        for (slot in range) {
            val item = slots.optJSONObject(slot)
            val selected = selection == (area to slot)
            val cell = FrameLayout(context).apply {
                background = slotBackground(selected, hotbar)
                setOnClickListener { callbacks.onSlotClick(area, slot) }
                setOnLongClickListener {
                    if (item != null) callbacks.onSlotLongClick(area, slot, item.getInt("count"))
                    true
                }
            }
            if (item != null) {
                val code = if (area == "chest") slot else 54 + slot
                populateSlot(cell, code, item, artwork[item.getString("id") to item.getInt("aux")])
            }
            grid.addView(cell, GridLayout.LayoutParams().apply {
                width = slotPx
                height = slotPx
                setMargins(gap / 2, gap / 2, gap / 2, gap / 2)
            })
        }
    }

    private fun populateSlot(cell: FrameLayout, code: Int, item: org.json.JSONObject, bmp: Bitmap?) {
        val icon = ImageView(context).apply {
            if (bmp != null) setImageBitmap(bmp)
            scaleType = ImageView.ScaleType.FIT_CENTER
            setPadding(d * 3, d * 3, d * 3, d * 3)
        }
        cell.addView(icon, FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
        val fallback = if (bmp == null) TextView(context).apply {
            text = item.getString("name").take(2)
            textSize = 9.5f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            gravity = Gravity.CENTER
            setTextColor(KraftKit.ink(context))
        }.also { cell.addView(it, FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT)) } else null
        slotEntries[code] = SlotEntry(icon, fallback, bmp)
        val count = item.getInt("count")
        if (count > 1) {
            cell.addView(TextView(context).apply {
                text = count.toString()
                textSize = 9f
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                setTextColor(Color.WHITE)
                background = GradientDrawable().apply {
                    setColor(0xb820160f.toInt())
                    cornerRadius = d * 2f
                }
                setPadding(d * 3, 0, d * 3, 0)
            }, FrameLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT, Gravity.BOTTOM or Gravity.END).apply {
                setMargins(0, 0, d * 2, d * 1)
            })
        }
    }

    private fun slotBackground(selected: Boolean, hotbar: Boolean): GradientDrawable = GradientDrawable().apply {
        setColor(KraftKit.slotColor(context))
        cornerRadius = d * 2f
        val strokeColor = when {
            selected -> KraftKit.vermilion(context)
            hotbar -> KraftKit.brass(context)
            else -> KraftKit.softOutline(context)
        }
        setStroke(if (selected) d * 2 else d.coerceAtLeast(1), strokeColor)
    }
}
