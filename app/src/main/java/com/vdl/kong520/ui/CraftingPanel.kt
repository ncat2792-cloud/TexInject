package com.vdl.kong520.ui

import android.app.Activity
import android.app.Dialog
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.os.Handler
import android.os.Looper
import android.text.Editable
import android.text.InputFilter
import android.text.InputType
import android.text.TextWatcher
import android.view.Window
import android.view.WindowManager
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputMethodManager
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.nativeData
import org.json.JSONArray
import org.json.JSONObject
import java.text.DateFormat
import java.util.Date
import java.util.concurrent.Executor

internal class CraftingPanel(private val activity: Activity, private val worker: Executor) : Dialog(KraftScale.context(activity)) {
    private val main = Handler(Looper.getMainLooper())
    private val metrics = context.resources.displayMetrics
    private val ink = KraftSurface.title(context)
    private val muted = KraftSurface.body(context)
    private val accent = KraftSurface.primary(context)
    private val search = field("中文名称 / 物品 ID")
    private val quantity = field("1–1000000")
    private val selected = label("尚未选择目标", 14f, accent)
    private val status = label("输入名称或物品 ID，点击搜索目标", 13f, muted)
    private val rows = column()
    private val results = KraftKit.scrollView(context).apply { addView(rows) }
    private val submit = button("生成 / 更新清单", primary = true) { calculate() }
    private val find = button("搜索目标") { searchTargets() }
    private var choice: Dialog? = null
    private var target: JSONObject? = null
    private val selections = mutableMapOf<String, String>()
    private var generation = 0

    init {
        requestWindowFeature(Window.FEATURE_NO_TITLE)
        setOwnerActivity(activity)
        val root = LinearLayout(context).apply {
            background = KraftSurface(context, KraftSurface.Role.SHEET)
            setPadding(dp(20), dp(16), dp(20), dp(16))
        }
        val controls = column()
        controls.addView(heading("合成备料清单"))
        controls.addView(search)
        controls.addView(find)
        controls.addView(selected)
        controls.addView(label("目标总数，含背包已有成品", 12f, muted))
        controls.addView(quantity)
        controls.addView(submit)
        controls.addView(label("只计算快捷栏和主背包。可在结果中改选配方和材料。", 12f, muted))
        val left = column()
        left.addView(KraftKit.scrollView(context).apply { addView(controls) }, LinearLayout.LayoutParams(-1, 0, 1f))
        left.addView(button("关闭") { dismiss() })
        val right = column().apply {
            background = KraftSurface(context, KraftSurface.Role.SLOT, deckled = false)
            setPadding(dp(10), dp(6), dp(10), dp(6))
            addView(status)
            addView(results, LinearLayout.LayoutParams(-1, 0, 1f))
        }
        root.addView(left, LinearLayout.LayoutParams(0, -1, 0.36f))
        root.addView(right, LinearLayout.LayoutParams(0, -1, 0.64f).apply { marginStart = dp(14) })
        setContentView(root)
        search.filters = arrayOf(InputFilter.LengthFilter(160))
        search.imeOptions = EditorInfo.IME_ACTION_SEARCH
        search.setOnEditorActionListener { _, action, _ ->
            if (action == EditorInfo.IME_ACTION_SEARCH && find.isEnabled) searchTargets()
            action == EditorInfo.IME_ACTION_SEARCH
        }
        quantity.inputType = InputType.TYPE_CLASS_NUMBER
        quantity.setText("1")
        search.onEdit {
            clearTarget()
            reset("搜索词已修改，请重新搜索")
        }
        quantity.onEdit { if (target != null) reset("数量已修改，请更新清单") }
        setBusy(false)
    }

    override fun onStart() {
        super.onStart()
        window!!.apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
            setLayout(minOf(dp(960), (metrics.widthPixels * .94f).toInt()),
                minOf(dp(590), (metrics.heightPixels * .88f).toInt()))
        }
    }

    override fun onStop() {
        generation++
        choice?.dismiss()
        super.onStop()
    }

    private fun dp(value: Int) = (value * metrics.density).toInt()
    private fun column() = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }

    private fun label(value: String, size: Float = 14f, color: Int = ink) = TextView(context).apply {
        text = value
        textSize = size
        setTextColor(color)
        setPadding(dp(8), dp(6), dp(8), dp(6))
    }

    private fun heading(value: String) = label(value, 17f).apply {
        typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
        setPadding(dp(8), dp(12), dp(8), dp(6))
    }

    private fun field(prompt: String) = EditText(context).apply {
        hint = prompt
        textSize = 14f
        setSingleLine()
        setHintTextColor(KraftSurface.hint(context))
        setTextColor(ink)
        setPadding(dp(8), 0, dp(8), 0)
        minHeight = dp(44)
        KraftKit.styleInput(this)
    }

    private fun EditText.onEdit(changed: () -> Unit) {
        addTextChangedListener(object : TextWatcher {
            override fun afterTextChanged(text: Editable?) = changed()
            override fun beforeTextChanged(text: CharSequence?, start: Int, count: Int, after: Int) = Unit
            override fun onTextChanged(text: CharSequence?, start: Int, before: Int, count: Int) = Unit
        })
    }

    private fun button(title: String, primary: Boolean = false, action: () -> Unit) =
        KraftDialog.button(context, title, primary = primary, onClick = action).apply { minHeight = dp(40) }

    private fun card(title: String, detail: String) = column().apply {
        background = KraftSurface(context, KraftSurface.Role.CARD, deckled = false)
        addView(label(title, 15f))
        addView(label(detail, 13f, muted))
        rows.addView(this, LinearLayout.LayoutParams(-1, -2).apply { bottomMargin = dp(6) })
    }

    private fun clearTarget() {
        target = null
        selected.text = "尚未选择目标"
        selections.clear()
    }

    private fun reset(message: String) {
        generation++
        status.text = message
        rows.removeAllViews()
        results.scrollTo(0, 0)
        setBusy(false)
    }

    private fun setBusy(busy: Boolean) {
        find.isEnabled = !busy
        submit.isEnabled = !busy && target != null
        submit.alpha = if (submit.isEnabled) 1f else .5f
        search.isEnabled = !busy
        quantity.isEnabled = !busy
    }

    private fun request(operation: String, args: JSONObject, showResult: (JSONObject) -> Unit) {
        context.getSystemService(InputMethodManager::class.java).hideSoftInputFromWindow(search.windowToken, 0)
        setBusy(true)
        val current = generation
        worker.execute {
            try {
                val reply = nativeData(Native.action("crafting", operation, args.toString()))
                main.post {
                    if (current != generation) return@post
                    setBusy(false)
                    showResult(reply)
                }
            } catch (failure: NativeFailure) {
                main.post { if (current == generation) reset(failure.message.orEmpty()) }
            }
        }
    }

    private fun searchTargets() {
        clearTarget()
        reset("正在搜索内置配方…")
        request("targets", JSONObject().put("query", search.text.toString())) { reply ->
            val targets = reply.getJSONArray("targets")
            val total = reply.getInt("total")
            status.text = when {
                total == 0 -> "没有匹配的配方，请尝试中文名或物品 ID"
                total > targets.length() -> "找到 $total 个目标，显示前 80 个"
                else -> "找到 $total 个目标，点击选择"
            }
            for (index in 0 until targets.length()) {
                val item = targets.getJSONObject(index)
                val name = item.getString("name")
                val key = item.getString("key")
                card(name, key).setOnClickListener {
                    target = item
                    selected.text = "$name\n$key"
                    reset("已选择 $name，设置数量后生成清单")
                }
            }
        }
    }

    private fun calculate() {
        val count = quantity.text.toString().toIntOrNull()
        if (count == null || count !in 1..1_000_000) {
            KraftToast.rejectInput(activity, quantity, "请输入 1–1000000 的整数")
            return
        }
        val request = JSONObject().put("recipe", checkNotNull(target).getString("recipe"))
            .put("quantity", count).put("selections", JSONObject(selections.toMap()))
        reset("正在读取背包并计算材料…")
        request("checklist", request, ::render)
    }

    private fun render(plan: JSONObject) {
        if (!plan.getBoolean("ready")) {
            status.text = when (val code = plan.getString("error")) {
                "quantity_limit", "quantity_overflow" -> "材料总量超出上限，请减少数量"
                "depth_limit", "node_limit", "estimate_limit", "search_limit", "input_limit" -> "配方展开过于复杂，请减少数量或改选配方"
                else -> "本次未生成清单（$code）"
            }
            return
        }
        status.text = if (plan.getBoolean("inventoryApplied")) {
            val world = plan.getString("worldId").substringAfter(":v1:").take(8)
            "本次背包快照 · 存档 $world · 维度 ${plan.getInt("dimension")}"
        } else "纯配方清单 · 未抵扣背包（${plan.getString("inventoryError")}）"
        val requested = plan.getLong("requested")
        val owned = plan.getLong("targetFromInventory")
        card("${target!!.getString("name")} ×$requested", "已有成品 $owned · 还需获得 ${requested - owned}")
        rows.addView(heading("材料缺口"))
        if (plan.has("locationError")) rows.addView(label(plan.getString("locationError"), 12f, muted))
        val materials = plan.getJSONArray("materials")
        if (materials.length() == 0) {
            rows.addView(label(if (owned >= requested) "背包已有足够的成品" else "现有材料已满足需求"))
        }
        materials.display(256) { _, item ->
            val counts = "需要 ${item.getLong("required")} · 背包 ${item.getLong("fromInventory")} · 仍缺 ${item.getLong("missing")}"
            card(item.getString("name"), counts)
            if (item.has("locations")) showLocations(item.getJSONArray("locations"))
        }
        showChoices(plan.getJSONArray("decisions"))
        val steps = plan.getJSONArray("steps")
        if (steps.length() > 0) rows.addView(heading("制作顺序"))
        steps.display(128) { index, step ->
            val title = "${index + 1}. ${step.getString("name")} · ${station(step.getString("station"))}"
            val counts = "制作 ${step.getLong("batches")} 次，产出 ${step.getLong("produced")}"
            card(title, counts + "\n" + quantities(step.getJSONArray("ingredients")))
        }
        val extra = plan.getJSONArray("leftovers")
        if (extra.length() > 0) rows.addView(cardText("预计剩余", extra))
        val used = plan.getJSONArray("inventoryUsed")
        if (used.length() > 0) rows.addView(cardText("本次抵扣", used))
        rows.addView(heading("计算范围与提示"))
        rows.addView(label("内置配方 ${plan.getInt("recipeCount")} 条 · ${plan.getString("sourceVersion")}\n" +
            "不含自定义配方、燃料、工作台建造和动态 NBT。库存变化后请手动更新。", 12f, muted))
        plan.getJSONArray("warnings").display(32) { _, warning ->
            val text = when (val code = warning.getString("code")) {
                "unknown_recipe" -> "${warning.getString("name")}没有收录配方，请直接收集"
                "cycle_material" -> "${warning.getString("name")}存在循环转换，请直接收集"
                "stale_selection" -> "旧选项已失效，请确认当前材料和配方"
                "fuel_not_included" -> "请另备熔炼燃料"
                else -> code
            }
            rows.addView(label(text, 12f, muted))
        }
    }

    private fun showLocations(locations: JSONArray) {
        if (locations.length() == 0) rows.addView(label("当前存档/维度没有该材料的箱子记录", 12f, muted))
        val timestamp = DateFormat.getDateTimeInstance(DateFormat.SHORT, DateFormat.SHORT)
        for (index in 0 until locations.length()) {
            val box = locations.getJSONObject(index)
            val coordinates = listOf("x", "y", "z").joinToString(", ") { box.getInt(it).toString() }
            val time = timestamp.format(Date(box.getLong("observedAt")))
            rows.addView(label("箱子 $coordinates · 上次有 ${box.getLong("count")}\n记录时间 $time（可能已变化）", 12f, muted))
        }
    }

    private fun showChoices(decisions: JSONArray) {
        if (decisions.length() > 0) rows.addView(heading("配方与替代材料"))
        for (index in 0 until decisions.length()) {
            val decision = decisions.getJSONObject(index)
            selections[decision.getString("key")] = decision.getString("selectedValue")
        }
        decisions.display(64) { _, decision ->
            val options = decision.getJSONArray("options")
            val key = decision.getString("key")
            val recipe = decision.getString("kind") == "recipe"
            val labels = Array(options.length()) { index ->
                val option = options.getJSONObject(index)
                val name = option.getString("name")
                if (recipe) station(option.getString("station")) + " · " + name else name
            }
            val current = labels.indices.first { options.getJSONObject(it).getString("value") == selections[key] }
            card(decision.getString("subject") + " · 点击更改", labels[current]).setOnClickListener {
                val marked = Array(labels.size) { idx -> if (idx == current) "✓ ${labels[idx]}" else labels[idx] }
                choice = KraftDialog.items(
                    context = context,
                    title = if (recipe) "选择合成配方" else "选择替代材料",
                    items = marked,
                    onSelected = { index ->
                        selections[key] = options.getJSONObject(index).getString("value")
                        reset("选项已修改，请重新生成清单")
                    },
                    negative = "取消"
                ).also { it.show() }
            }
        }
    }

    private fun JSONArray.display(limit: Int, render: (Int, JSONObject) -> Unit) {
        for (index in 0 until minOf(limit, length())) render(index, getJSONObject(index))
        if (length() > limit) rows.addView(label("另有 ${length() - limit} 项未展开", 12f, muted))
    }

    private fun cardText(title: String, items: JSONArray) = label("$title\n" + quantities(items), 13f)

    private fun quantities(items: JSONArray) = (0 until items.length()).joinToString("  +  ") { index ->
        val item = items.getJSONObject(index)
        "${item.getString("name")} ×${item.getLong("count")}"
    }

    private fun station(id: String) = when (id.substringAfter(':')) {
        "crafting_table", "crafting" -> "工作台"
        "furnace" -> "熔炉"
        "blast_furnace" -> "高炉"
        "smoker" -> "烟熏炉"
        "stonecutter" -> "切石机"
        "cartography_table" -> "制图台"
        else -> id
    }
}
