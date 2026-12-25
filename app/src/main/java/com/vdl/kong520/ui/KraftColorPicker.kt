package com.vdl.kong520.ui

import android.app.Dialog
import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.Typeface
import android.text.Editable
import android.text.InputType
import android.text.TextWatcher
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.SeekBar
import android.widget.TextView
import java.util.Locale

internal object KraftColorPicker {
    data class Handle(
        val readHex: () -> String,
        val applyHex: (String) -> Unit
    )

    private val presets = intArrayOf(
        0xFFFFFFFF.toInt(), 0xFF36C8FF.toInt(), 0xFF66D9FF.toInt(), 0xFF4C7DFF.toInt(),
        0xFFA86BFF.toInt(), 0xFFFF5CD6.toInt(), 0xFFFF4D5E.toInt(), 0xFFFF9B38.toInt(),
        0xFFFFD17A.toInt(), 0xFFFFEE58.toInt(), 0xFF2EE86C.toInt(), 0xFFA8FF3E.toInt()
    )

    fun formatHex(color: Int): String = String.format(Locale.US, "#%06X", color and 0xFFFFFF)

    fun bind(
        ui: Context,
        parent: LinearLayout,
        title: String,
        initialHex: String,
        showDialog: (Dialog) -> Unit
    ): Handle {
        fun dp(v: Int) = KraftKit.dp(ui, v)
        var selectedColor = KraftKit.parseColorOrNull(initialHex) ?: Color.WHITE

        val section = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(0, dp(6), 0, dp(4))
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
        val hexBadge = TextView(ui).apply {
            textSize = 11.5f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.vermilion(ui))
        }
        header.addView(hexBadge)
        section.addView(header)

        val previewSwatch = View(ui).apply { isClickable = true; isFocusable = true }
        val hexChip = TextView(ui).apply {
            textSize = 12.5f
            typeface = Typeface.MONOSPACE
            gravity = Gravity.CENTER_VERTICAL
            setTextColor(KraftKit.ink(ui))
            background = KraftKit.inputSurface(ui)
            setPadding(dp(10), dp(5), dp(10), dp(5))
            isClickable = true
            isFocusable = true
        }
        val presetViews = mutableListOf<Pair<Int, View>>()

        fun refreshVisuals() {
            val hex = formatHex(selectedColor)
            hexBadge.text = hex
            hexChip.text = hex
            previewSwatch.background = KraftKit.stampBox(
                ui,
                fillColor = selectedColor or 0xFF000000.toInt(),
                borderColor = KraftKit.ink(ui),
                innerFrameColor = 0x55FFF8E6,
                radiusDp = 2f
            )
            val rgb = selectedColor and 0xFFFFFF
            for ((presetColor, chip) in presetViews) {
                val active = (presetColor and 0xFFFFFF) == rgb
                chip.background = KraftKit.stampBox(
                    ui,
                    fillColor = presetColor,
                    borderColor = if (active) KraftKit.vermilion(ui) else KraftKit.outline(ui),
                    innerFrameColor = if (active) 0xCCFFFFFF.toInt() else null,
                    radiusDp = 2f
                )
                chip.scaleX = if (active) 1.06f else 1f
                chip.scaleY = if (active) 1.06f else 1f
            }
        }

        val openPicker = {
            openDialog(ui, title, selectedColor, showDialog) { picked ->
                selectedColor = picked or 0xFF000000.toInt()
                refreshVisuals()
            }
        }
        previewSwatch.setOnClickListener { openPicker() }
        hexChip.setOnClickListener { openPicker() }
        KraftKit.bindPressFeedback(previewSwatch)
        KraftKit.bindPressFeedback(hexChip)

        val pickerBtn = TextView(ui).apply {
            text = "调色板"
            textSize = 11.5f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            gravity = Gravity.CENTER
            setSingleLine(true)
            setPadding(dp(10), 0, dp(10), 0)
            setTextColor(KraftKit.ink(ui))
            background = KraftKit.secondaryButton(ui)
            KraftKit.bindPressFeedback(this)
            setOnClickListener { openPicker() }
        }
        val controlRow = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            addView(previewSwatch, LinearLayout.LayoutParams(dp(34), dp(28)).apply { marginEnd = dp(8) })
            addView(hexChip, LinearLayout.LayoutParams(0, dp(30), 1f).apply { marginEnd = dp(8) })
            addView(pickerBtn, LinearLayout.LayoutParams(WRAP_CONTENT, dp(30)))
        }
        section.addView(controlRow, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = dp(4) })

        val columns = 6
        for (rowStart in presets.indices step columns) {
            val row = LinearLayout(ui).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
            }
            for (idx in rowStart until minOf(rowStart + columns, presets.size)) {
                val colorValue = presets[idx]
                val chip = View(ui).apply {
                    isClickable = true
                    isFocusable = true
                    KraftKit.bindPressFeedback(this)
                    setOnClickListener {
                        selectedColor = colorValue
                        refreshVisuals()
                    }
                }
                presetViews += colorValue to chip
                row.addView(chip, LinearLayout.LayoutParams(0, dp(22), 1f).apply {
                    if (idx > rowStart) marginStart = dp(5)
                })
            }
            section.addView(row, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = dp(5) })
        }

        refreshVisuals()
        parent.addView(section, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        return Handle(
            readHex = { formatHex(selectedColor) },
            applyHex = { raw ->
                selectedColor = KraftKit.parseColorOrNull(raw) ?: Color.WHITE
                refreshVisuals()
            }
        )
    }

    fun openDialog(
        ui: Context,
        title: String,
        initialColor: Int,
        showDialog: (Dialog) -> Unit,
        onSelected: (Int) -> Unit
    ) {
        fun dp(v: Int) = KraftKit.dp(ui, v)
        val hsv = FloatArray(3)
        Color.colorToHSV(initialColor or 0xFF000000.toInt(), hsv)
        var currentColor = initialColor or 0xFF000000.toInt()
        var syncing = false

        val body = LinearLayout(ui).apply { orientation = LinearLayout.VERTICAL }
        val svPad = SaturationValueView(ui)
        val hueBar = HueBarView(ui)
        val newSwatch = View(ui)
        val hexInput = EditText(ui).apply {
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
            setSingleLine(true)
            textSize = 12.5f
            typeface = Typeface.MONOSPACE
            setTextColor(KraftKit.ink(ui))
            KraftKit.styleInput(this)
            setPadding(dp(8), dp(4), dp(8), dp(4))
        }
        val rgbBars = arrayOfNulls<SeekBar>(3)
        val rgbLabels = arrayOfNulls<TextView>(3)

        fun updatePreview(updateHexField: Boolean) {
            val hex = formatHex(currentColor)
            newSwatch.background = KraftKit.stampBox(ui, currentColor, KraftKit.ink(ui), 0x55FFF8E6, 2f)
            if (updateHexField && hexInput.text.toString() != hex) {
                hexInput.setText(hex)
                hexInput.setSelection(hex.length)
            }
        }

        fun syncFromHsv() {
            syncing = true
            currentColor = Color.HSVToColor(hsv)
            svPad.setHsv(hsv[0], hsv[1], hsv[2])
            hueBar.setHue(hsv[0])
            val channels = intArrayOf(Color.red(currentColor), Color.green(currentColor), Color.blue(currentColor))
            for (i in 0..2) {
                rgbBars[i]?.progress = channels[i]
                rgbLabels[i]?.text = channels[i].toString()
            }
            updatePreview(updateHexField = true)
            syncing = false
        }

        fun syncFromRgb(r: Int, g: Int, b: Int, updateHexField: Boolean) {
            syncing = true
            currentColor = Color.rgb(r, g, b)
            Color.colorToHSV(currentColor, hsv)
            svPad.setHsv(hsv[0], hsv[1], hsv[2])
            hueBar.setHue(hsv[0])
            val channels = intArrayOf(r, g, b)
            for (i in 0..2) {
                if (rgbBars[i]?.progress != channels[i]) rgbBars[i]?.progress = channels[i]
                rgbLabels[i]?.text = channels[i].toString()
            }
            updatePreview(updateHexField)
            syncing = false
        }

        svPad.onChange = { sat, value ->
            if (!syncing) {
                hsv[1] = sat
                hsv[2] = value
                syncFromHsv()
            }
        }
        hueBar.onChange = { hue ->
            if (!syncing) {
                hsv[0] = hue
                syncFromHsv()
            }
        }

        val canvasRow = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            addView(svPad, LinearLayout.LayoutParams(0, dp(132), 1f))
            addView(hueBar, LinearLayout.LayoutParams(dp(30), dp(132)).apply { marginStart = dp(10) })
        }
        body.addView(canvasRow, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))

        val names = arrayOf("R", "G", "B")
        for (channel in 0..2) {
            val row = LinearLayout(ui).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
            }
            row.addView(TextView(ui).apply {
                text = names[channel]
                textSize = 11.5f
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                setTextColor(KraftKit.ink(ui))
            }, LinearLayout.LayoutParams(dp(18), WRAP_CONTENT))
            val valueLabel = TextView(ui).apply {
                textSize = 11f
                gravity = Gravity.END
                typeface = Typeface.MONOSPACE
                setTextColor(KraftKit.vermilion(ui))
            }
            val bar = SeekBar(ui).apply {
                max = 255
                splitTrack = false
                progressDrawable = KraftKit.brassRulerTrack(ui)
                thumb = KraftKit.brassThumb(ui)
                setPadding(dp(8), dp(2), dp(8), dp(2))
                setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                    override fun onProgressChanged(seekBar: SeekBar, progress: Int, fromUser: Boolean) {
                        if (syncing || !fromUser) return
                        val r = if (channel == 0) progress else Color.red(currentColor)
                        val g = if (channel == 1) progress else Color.green(currentColor)
                        val b = if (channel == 2) progress else Color.blue(currentColor)
                        syncFromRgb(r, g, b, updateHexField = true)
                    }
                    override fun onStartTrackingTouch(seekBar: SeekBar) = Unit
                    override fun onStopTrackingTouch(seekBar: SeekBar) = Unit
                })
            }
            rgbBars[channel] = bar
            rgbLabels[channel] = valueLabel
            row.addView(bar, LinearLayout.LayoutParams(0, dp(26), 1f))
            row.addView(valueLabel, LinearLayout.LayoutParams(dp(30), WRAP_CONTENT))
            body.addView(row, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = dp(4) })
        }

        val oldSwatch = View(ui).apply {
            background = KraftKit.stampBox(ui, initialColor or 0xFF000000.toInt(), KraftKit.outline(ui), null, 2f)
        }
        hexInput.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) = Unit
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) = Unit
            override fun afterTextChanged(s: Editable?) {
                if (syncing) return
                val raw = s?.toString()?.trim().orEmpty()
                if (raw.length != 7 || raw[0] != '#') return
                val parsed = KraftKit.parseColorOrNull(raw) ?: return
                syncFromRgb(Color.red(parsed), Color.green(parsed), Color.blue(parsed), updateHexField = false)
            }
        })
        val previewRow = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            addView(oldSwatch, LinearLayout.LayoutParams(dp(28), dp(28)))
            addView(TextView(ui).apply {
                text = "→"
                textSize = 13f
                setTextColor(KraftKit.inkSecondary(ui))
                gravity = Gravity.CENTER
            }, LinearLayout.LayoutParams(dp(20), WRAP_CONTENT))
            addView(newSwatch, LinearLayout.LayoutParams(dp(34), dp(28)).apply { marginEnd = dp(10) })
            addView(hexInput, LinearLayout.LayoutParams(0, dp(30), 1f))
        }
        body.addView(previewRow, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = dp(8) })

        syncFromHsv()
        val dialog = KraftDialog.build(
            context = ui,
            title = "$title · 调色板",
            body = KraftKit.scrollView(ui).apply { addView(body) },
            actions = listOf(
                KraftDialog.Action("取消", primary = false),
                KraftDialog.Action("确定", primary = true) { _, _ -> onSelected(currentColor) }
            ),
            maxWidthDp = 400
        )
        showDialog(dialog)
    }

    private class SaturationValueView(context: Context) : View(context) {
        var onChange: ((Float, Float) -> Unit)? = null
        private var hue = 0f
        private var sat = 1f
        private var value = 1f
        private val density = context.resources.displayMetrics.density
        private val huePaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val darkPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val borderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 1.2f * density
            color = KraftKit.ink(context)
        }
        private val ringOuter = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 2.2f * density
            color = Color.WHITE
        }
        private val ringInner = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 1.2f * density
            color = Color.BLACK
        }
        private val rect = RectF()

        fun setHsv(h: Float, s: Float, v: Float) {
            val hueChanged = hue != h
            hue = h; sat = s; value = v
            if (hueChanged && width > 0) rebuildHueShader()
            invalidate()
        }

        private fun rebuildHueShader() {
            val pure = Color.HSVToColor(floatArrayOf(hue, 1f, 1f))
            huePaint.shader = LinearGradient(0f, 0f, width.toFloat(), 0f, Color.WHITE, pure, Shader.TileMode.CLAMP)
        }

        override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
            super.onSizeChanged(w, h, oldw, oldh)
            if (w <= 0 || h <= 0) return
            rebuildHueShader()
            darkPaint.shader = LinearGradient(0f, 0f, 0f, h.toFloat(), 0x00000000, 0xFF000000.toInt(), Shader.TileMode.CLAMP)
        }

        override fun onDraw(canvas: Canvas) {
            if (width <= 0 || height <= 0) return
            val radius = 3f * density
            rect.set(0f, 0f, width.toFloat(), height.toFloat())
            canvas.drawRoundRect(rect, radius, radius, huePaint)
            canvas.drawRoundRect(rect, radius, radius, darkPaint)
            rect.inset(0.6f * density, 0.6f * density)
            canvas.drawRoundRect(rect, radius, radius, borderPaint)
            val cx = (sat * width).coerceIn(0f, width.toFloat())
            val cy = ((1f - value) * height).coerceIn(0f, height.toFloat())
            canvas.drawCircle(cx, cy, 6.5f * density, ringOuter)
            canvas.drawCircle(cx, cy, 5.2f * density, ringInner)
        }

        override fun onTouchEvent(event: MotionEvent): Boolean {
            if (width <= 0 || height <= 0) return false
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN, MotionEvent.ACTION_MOVE, MotionEvent.ACTION_UP -> {
                    parent?.requestDisallowInterceptTouchEvent(true)
                    sat = (event.x / width.toFloat()).coerceIn(0f, 1f)
                    value = (1f - event.y / height.toFloat()).coerceIn(0f, 1f)
                    invalidate()
                    onChange?.invoke(sat, value)
                    return true
                }
            }
            return super.onTouchEvent(event)
        }
    }

    private class HueBarView(context: Context) : View(context) {
        var onChange: ((Float) -> Unit)? = null
        private var hue = 0f
        private val density = context.resources.displayMetrics.density
        private val barPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val borderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 1.2f * density
            color = KraftKit.ink(context)
        }
        private val indicatorFill = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.WHITE }
        private val indicatorStroke = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 1.4f * density
            color = KraftKit.ink(context)
        }
        private val rect = RectF()

        fun setHue(h: Float) {
            hue = h.coerceIn(0f, 360f)
            invalidate()
        }

        override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
            super.onSizeChanged(w, h, oldw, oldh)
            if (w <= 0 || h <= 0) return
            val stops = intArrayOf(
                0xFFFF0000.toInt(), 0xFFFFFF00.toInt(), 0xFF00FF00.toInt(),
                0xFF00FFFF.toInt(), 0xFF0000FF.toInt(), 0xFFFF00FF.toInt(), 0xFFFF0000.toInt()
            )
            barPaint.shader = LinearGradient(0f, 0f, 0f, h.toFloat(), stops, null, Shader.TileMode.CLAMP)
        }

        override fun onDraw(canvas: Canvas) {
            if (width <= 0 || height <= 0) return
            val radius = 3f * density
            rect.set(0f, 0f, width.toFloat(), height.toFloat())
            canvas.drawRoundRect(rect, radius, radius, barPaint)
            rect.inset(0.6f * density, 0.6f * density)
            canvas.drawRoundRect(rect, radius, radius, borderPaint)
            val cy = (hue / 360f * height).coerceIn(3f * density, height - 3f * density)
            rect.set(1f * density, cy - 3f * density, width - 1f * density, cy + 3f * density)
            canvas.drawRoundRect(rect, 2f * density, 2f * density, indicatorFill)
            canvas.drawRoundRect(rect, 2f * density, 2f * density, indicatorStroke)
        }

        override fun onTouchEvent(event: MotionEvent): Boolean {
            if (height <= 0) return false
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN, MotionEvent.ACTION_MOVE, MotionEvent.ACTION_UP -> {
                    parent?.requestDisallowInterceptTouchEvent(true)
                    hue = ((event.y / height.toFloat()).coerceIn(0f, 1f) * 360f).coerceAtMost(359.9f)
                    invalidate()
                    onChange?.invoke(hue)
                    return true
                }
            }
            return super.onTouchEvent(event)
        }
    }
}
