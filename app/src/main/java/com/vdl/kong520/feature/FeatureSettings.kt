package com.vdl.kong520.feature

import android.app.Activity
import android.content.Context
import android.app.Dialog
import android.graphics.Typeface
import android.text.InputType
import android.view.Gravity
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.CheckBox
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.SeekBar
import android.widget.TextView
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.ui.KraftColorPicker
import com.vdl.kong520.ui.KraftDialog
import com.vdl.kong520.ui.KraftKit
import com.vdl.kong520.ui.KraftScale
import org.json.JSONObject
import java.util.Locale
import java.util.concurrent.Executor
import kotlin.math.roundToInt

internal class FeatureSettings(
    private val activity: Activity,
    private val worker: Executor,
    private val show: (Dialog) -> Unit,
    private val message: (String) -> Unit
) {
    private val ui: Context = KraftScale.context(activity)
    data class InlineBinding(
        val apply: (TextView) -> Unit,
        val reset: ((TextView) -> Unit)?
    )

    private data class FieldControl(
        val read: () -> Any,
        val applyDefault: (() -> Unit)?
    )

    fun open(feature: FeatureDescriptor) {
        worker.execute {
            try {
                val status = FeatureRegistry.query(feature.id)
                activity.runOnUiThread { present(feature, status) }
            } catch (error: NativeFailure) {
                activity.runOnUiThread { message(requireNotNull(error.message)) }
            }
        }
    }

    private fun present(feature: FeatureDescriptor, status: JSONObject) {
        val content = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            val padding = KraftKit.dp(ui, 20)
            setPadding(padding, padding / 2, padding, padding / 2)
        }
        val controls = bindFields(content, feature, status, show)
        val problem = TextView(ui).apply { setTextColor(KraftKit.vermilion(ui)) }
        content.addView(problem)
        val dialog = KraftDialog.build(
            context = ui,
            title = feature.title + "设置",
            body = KraftKit.scrollView(ui).apply { addView(content) },
            actions = listOf(
                KraftDialog.Action("关闭", primary = false),
                KraftDialog.Action("盖章应用", primary = true, autoDismiss = false) { modal, save ->
                    submit(feature, controls, problem, save) { modal.dismiss() }
                }
            )
        )
        show(dialog)
    }

    /** Binds schema fields into the right workbench body and returns footer Apply & Reset triggers. */
    fun bindInline(
        parent: LinearLayout,
        feature: FeatureDescriptor,
        status: JSONObject,
        showChild: (Dialog) -> Unit = show,
        onSaved: () -> Unit
    ): InlineBinding {
        val controls = bindFields(parent, feature, status, showChild)
        val problem = TextView(ui).apply {
            textSize = 11f
            setTextColor(KraftKit.vermilion(ui))
            setPadding(0, KraftKit.dp(ui, 4), 0, 0)
        }
        parent.addView(problem)
        val hasDefaults = controls.values.isNotEmpty() && controls.values.all { it.applyDefault != null }
        val resetTrigger: ((TextView) -> Unit)? = if (!hasDefaults) null else { trigger ->
            for (control in controls.values) control.applyDefault?.invoke()
            submit(feature, controls, problem, trigger) {
                onSaved()
            }
        }
        return InlineBinding(
            apply = { trigger ->
                submit(feature, controls, problem, trigger) {
                    onSaved()
                }
            },
            reset = resetTrigger
        )
    }

    private fun bindFields(
        parent: LinearLayout,
        feature: FeatureDescriptor,
        status: JSONObject,
        showChild: (Dialog) -> Unit
    ): LinkedHashMap<String, FieldControl> {
        val controls = linkedMapOf<String, FieldControl>()
        for (index in 0 until feature.settings.length()) {
            val field = feature.settings.getJSONObject(index)
            val key = field.getString("key")
            controls[key] = addField(parent, field, status.get(key), showChild)
        }
        return controls
    }

    private fun submit(
        feature: FeatureDescriptor,
        controls: Map<String, FieldControl>,
        problem: TextView,
        trigger: TextView,
        onSuccess: () -> Unit
    ) {
        trigger.isEnabled = false
        trigger.alpha = 0.55f
        problem.text = ""
        val request = JSONObject()
        try {
            for ((key, control) in controls) request.put(key, control.read())
        } catch (_: NumberFormatException) {
            problem.text = "数字格式无效"
            trigger.isEnabled = true
            trigger.alpha = 1f
            return
        }
        worker.execute {
            try {
                val result = FeatureRegistry.configure(feature.id, request, !feature.settingsPersistedByFeature)
                if (result.has("accepted")) check(result.getBoolean("accepted"))
                activity.runOnUiThread {
                    trigger.isEnabled = true
                    trigger.alpha = 1f
                    onSuccess()
                }
            } catch (error: NativeFailure) {
                activity.runOnUiThread {
                    problem.text = error.message
                    trigger.isEnabled = true
                    trigger.alpha = 1f
                }
            }
        }
    }

    private fun addField(
        parent: LinearLayout,
        field: JSONObject,
        current: Any,
        showChild: (Dialog) -> Unit
    ): FieldControl {
        val key = field.getString("key")
        val title = field.getString("label")
        val type = field.getString("type")
        val hasDefault = field.has("default") && !field.isNull("default")

        if (type == "boolean") {
            val checkbox = CheckBox(ui).apply {
                text = title
                textSize = 12f
                isChecked = current as Boolean
                minimumHeight = KraftKit.dp(ui, 34)
                setTextColor(KraftKit.ink(ui))
                KraftKit.styleCheckBox(this, KraftKit.mossOn(ui))
            }
            parent.addView(checkbox, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
            val reset: (() -> Unit)? = if (hasDefault) { { checkbox.isChecked = field.getBoolean("default") } } else null
            return FieldControl({ checkbox.isChecked }, reset)
        }
        if (type == "integer" && field.optString("widget") != "input") {
            val minimum = field.getInt("min")
            val maximum = field.getInt("max")
            val unit = if (field.has("unit")) field.getString("unit") else ""
            val rangeHint = if (unit.isEmpty()) "$minimum – $maximum" else "$minimum – $maximum $unit"
            val defaultVal = if (hasDefault) field.getInt("default") else null
            return addBrassRulerSlider(parent, title, rangeHint, (current as Number).toInt(), minimum, maximum, unit, defaultVal)
        }
        if (type == "number" && field.has("min") && field.has("max") && field.optString("widget") != "input") {
            val minimum = field.getDouble("min")
            val maximum = field.getDouble("max")
            val unit = if (field.has("unit")) field.getString("unit") else ""
            val defaultVal = if (hasDefault) field.getDouble("default") else null
            return addDecimalRulerSlider(parent, title, (current as Number).toDouble(), minimum, maximum, unit, defaultVal)
        }
        if (type == "color" || (type == "text" && key.contains("color", ignoreCase = true))) {
            val handle = KraftColorPicker.bind(ui, parent, title, current as String, showChild)
            val reset: (() -> Unit)? = if (hasDefault) { { handle.applyHex(field.getString("default")) } } else null
            return FieldControl({ handle.readHex() }, reset)
        }
        val label = TextView(ui).apply {
            text = title
            textSize = 12f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.ink(ui))
            setPadding(0, KraftKit.dp(ui, 6), 0, KraftKit.dp(ui, 3))
        }
        parent.addView(label)
        return when (type) {
            "integer" -> {
                val edit = styledInput(current.toString(),
                    InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_SIGNED)
                parent.addView(edit, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
                val reset: (() -> Unit)? = if (hasDefault) { { edit.setText(field.getLong("default").toString()) } } else null
                FieldControl({ edit.text.toString().toLong() }, reset)
            }
            "number" -> {
                val edit = styledInput(current.toString(),
                    InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL or InputType.TYPE_NUMBER_FLAG_SIGNED)
                parent.addView(edit, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
                val reset: (() -> Unit)? = if (hasDefault) { { edit.setText(field.getDouble("default").toString()) } } else null
                FieldControl({ edit.text.toString().toDouble() }, reset)
            }
            "choice" -> addChoice(parent, title, field, current, hasDefault, showChild)
            "text" -> {
                val edit = styledInput(current as String, InputType.TYPE_CLASS_TEXT)
                parent.addView(edit, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
                val reset: (() -> Unit)? = if (hasDefault) { { edit.setText(field.getString("default")) } } else null
                FieldControl({ edit.text.toString() }, reset)
            }
            else -> error("未知功能字段类型")
        }
    }

    /** Kraft choice slot: tapping opens a kraft item list instead of the platform Spinner popup. */
    private fun addChoice(
        parent: LinearLayout,
        title: String,
        field: JSONObject,
        current: Any,
        hasDefault: Boolean,
        showChild: (Dialog) -> Unit
    ): FieldControl {
        val choices = field.getJSONArray("choices")
        val rows = List(choices.length()) { choices.getJSONObject(it) }
        val labels = rows.map { it.getString("label") }
        var selected = rows.indexOfFirst { it.getString("value") == current }
        check(selected >= 0)
        val slot = TextView(ui).apply {
            textSize = 13f
            gravity = Gravity.CENTER_VERTICAL
            setSingleLine(true)
            setTextColor(KraftKit.ink(ui))
            background = KraftKit.inputSurface(ui)
            val padH = KraftKit.dp(ui, 10)
            val padV = KraftKit.dp(ui, 8)
            setPadding(padH, padV, padH, padV)
            KraftKit.bindPressFeedback(this)
        }
        fun select(index: Int) {
            selected = index
            slot.text = "${labels[index]}  ▾"
        }
        select(selected)
        slot.setOnClickListener {
            showChild(KraftDialog.items(ui, title, labels.toTypedArray(), onSelected = ::select))
        }
        parent.addView(slot, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        val reset: (() -> Unit)? = if (hasDefault) {
            {
                val index = rows.indexOfFirst { it.getString("value") == field.getString("default") }
                check(index >= 0)
                select(index)
            }
        } else null
        return FieldControl({ rows[selected].getString("value") }, reset)
    }

    private fun addDecimalRulerSlider(
        parent: LinearLayout,
        title: String,
        current: Double,
        minimum: Double,
        maximum: Double,
        unit: String,
        defaultValue: Double?
    ): FieldControl {
        val step = if (maximum - minimum >= 2.0) 0.05 else 0.01
        val steps = ((maximum - minimum) / step).roundToInt().coerceAtLeast(1)
        fun toProgress(value: Double): Int = ((value - minimum) / step).roundToInt().coerceIn(0, steps)
        fun fromProgress(progress: Int): Double {
            if (progress == steps) return maximum
            val raw = minimum + progress * step
            return (raw * 100.0).roundToInt() / 100.0
        }
        fun format(value: Double): String {
            val text = String.format(Locale.US, "%.2f", value)
            return if (unit.isEmpty()) text else "$text $unit"
        }
        val rangeHint = "${format(minimum)} – ${format(maximum)}"
        val section = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(0, KraftKit.dp(ui, 4), 0, KraftKit.dp(ui, 2))
        }
        val header = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        header.addView(TextView(ui).apply {
            text = title
            textSize = 12f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.ink(ui))
        }, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        val valueText = TextView(ui).apply {
            textSize = 11.5f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.vermilion(ui))
        }
        header.addView(valueText)
        section.addView(header)
        section.addView(TextView(ui).apply {
            text = rangeHint
            textSize = 9.5f
            setTextColor(KraftKit.inkMuted(ui))
            setPadding(0, KraftKit.dp(ui, 1), 0, 0)
        })
        val slider = SeekBar(ui).apply {
            max = steps
            progress = toProgress(current)
            splitTrack = false
            progressDrawable = KraftKit.brassRulerTrack(ui)
            thumb = KraftKit.brassThumb(ui)
            setPadding(KraftKit.dp(ui, 8), KraftKit.dp(ui, 4), KraftKit.dp(ui, 8), KraftKit.dp(ui, 4))
            valueText.text = format(fromProgress(progress))
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(view: SeekBar, progress: Int, fromUser: Boolean) {
                    valueText.text = format(fromProgress(progress))
                }
                override fun onStartTrackingTouch(view: SeekBar) = Unit
                override fun onStopTrackingTouch(view: SeekBar) = Unit
            })
        }
        section.addView(slider, LinearLayout.LayoutParams(MATCH_PARENT, KraftKit.dp(ui, 30)))
        parent.addView(section)
        val reset: (() -> Unit)? = defaultValue?.let { def -> { slider.progress = toProgress(def) } }
        return FieldControl({ fromProgress(slider.progress) }, reset)
    }

    private fun addBrassRulerSlider(
        parent: LinearLayout,
        title: String,
        rangeHint: String,
        current: Int,
        minimum: Int,
        maximum: Int,
        unit: String,
        defaultValue: Int?
    ): FieldControl {
        val section = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(0, KraftKit.dp(ui, 4), 0, KraftKit.dp(ui, 2))
        }
        val header = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        header.addView(TextView(ui).apply {
            text = title
            textSize = 12f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.ink(ui))
        }, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        val valueText = TextView(ui).apply {
            textSize = 11.5f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.vermilion(ui))
        }
        header.addView(valueText)
        section.addView(header)
        section.addView(TextView(ui).apply {
            text = rangeHint
            textSize = 9.5f
            setTextColor(KraftKit.inkMuted(ui))
            setPadding(0, KraftKit.dp(ui, 1), 0, 0)
        })
        fun format(v: Int) = if (unit.isEmpty()) "$v" else "$v $unit"
        val slider = SeekBar(ui).apply {
            max = (maximum - minimum).coerceAtLeast(1)
            progress = (current - minimum).coerceIn(0, max)
            splitTrack = false
            progressDrawable = KraftKit.brassRulerTrack(ui)
            thumb = KraftKit.brassThumb(ui)
            setPadding(KraftKit.dp(ui, 8), KraftKit.dp(ui, 4), KraftKit.dp(ui, 8), KraftKit.dp(ui, 4))
            valueText.text = format(minimum + progress)
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(view: SeekBar, progress: Int, fromUser: Boolean) {
                    valueText.text = format(minimum + progress)
                }
                override fun onStartTrackingTouch(view: SeekBar) = Unit
                override fun onStopTrackingTouch(view: SeekBar) = Unit
            })
        }
        section.addView(slider, LinearLayout.LayoutParams(MATCH_PARENT, KraftKit.dp(ui, 30)))
        parent.addView(section)
        val reset: (() -> Unit)? = defaultValue?.let { def ->
            { slider.progress = (def - minimum).coerceIn(0, slider.max) }
        }
        return FieldControl({ minimum + slider.progress }, reset)
    }

    private fun styledInput(initial: String, type: Int): EditText = EditText(ui).apply {
        inputType = type
        setSingleLine(true)
        textSize = 13f
        setTextColor(KraftKit.ink(ui))
        setHintTextColor(KraftKit.inkMuted(ui))
        KraftKit.styleInput(this)
        val padH = KraftKit.dp(ui, 10)
        val padV = KraftKit.dp(ui, 7)
        setPadding(padH, padV, padH, padV)
        setText(initial)
    }
}
