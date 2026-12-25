package com.vdl.kong520.ui

import android.content.ClipData
import android.content.Context
import android.graphics.Bitmap
import android.text.TextUtils
import android.view.DragEvent
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import org.json.JSONObject

/** Single Kraft pack card used in the two-column Resource Pack Manager dialog. */
internal object PackLibraryCard {
    fun build(
        ui: Context,
        packs: MutableList<JSONObject>,
        pack: JSONObject,
        index: Int,
        enabledCount: Int,
        icon: Bitmap?,
        onUpdate: (String) -> Unit,
        onRender: () -> Unit
    ): View {
        val dp = { v: Int -> KraftKit.dp(ui, v) }
        val id = pack.getString("id")
        val enabled = pack.getBoolean("enabled")
        val name = pack.getString("name")
        val mainPack = pack.optBoolean("main", false)
        val card = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            background = KraftSurface(ui, KraftSurface.Role.CARD, deckled = false, seed = 331L)
            setPadding(dp(9), dp(6), dp(8), dp(6))
        }
        val top = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        top.addView(ImageView(ui).apply {
            scaleType = ImageView.ScaleType.CENTER_CROP
            if (icon != null) setImageBitmap(icon) else setImageResource(android.R.drawable.ic_menu_gallery)
        }, LinearLayout.LayoutParams(dp(34), dp(34)).apply { marginEnd = dp(8) })
        val details = LinearLayout(ui).apply { orientation = LinearLayout.VERTICAL }
        details.addView(TextView(ui).apply {
            text = name
            textSize = 14f
            maxLines = 2
            ellipsize = TextUtils.TruncateAt.END
            setTextColor(KraftKit.ink(ui))
        })
        if (!mainPack) {
            val verArray = pack.optJSONArray("version")
            val ver = if (verArray != null && verArray.length() == 3) {
                "${verArray.getInt(0)}.${verArray.getInt(1)}.${verArray.getInt(2)}"
            } else ""
            val badge = if (pack.optBoolean("pendingUpdate", false)) "  待应用" else ""
            details.addView(TextView(ui).apply {
                text = ver + badge
                textSize = 11f
                setTextColor(KraftKit.inkSecondary(ui))
            })
        }
        top.addView(details, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
        if (!mainPack) {
            top.addView(KraftDialog.button(ui, "更新", primary = false) { onUpdate(id) },
                LinearLayout.LayoutParams(WRAP_CONTENT, dp(32)).apply { marginEnd = dp(5) })
        }
        top.addView(KraftDialog.button(ui, if (enabled) "停用" else "启用", primary = false) {
            pack.put("enabled", !enabled)
            packs.remove(pack)
            packs.add(if (!enabled) 0 else packs.count { it.getBoolean("enabled") }, pack)
            onRender()
        }, LinearLayout.LayoutParams(WRAP_CONTENT, dp(32)))
        card.addView(top)

        if (enabled) {
            val controls = LinearLayout(ui).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.END or Gravity.CENTER_VERTICAL
                setPadding(0, dp(4), 0, 0)
            }
            val drag = KraftDialog.button(ui, "≡", primary = false) {}.apply {
                setOnClickListener(null)
                isClickable = false
                isEnabled = enabledCount > 1
                alpha = if (enabledCount > 1) 1f else 0.4f
                setOnLongClickListener { handle ->
                    handle.startDragAndDrop(ClipData.newPlainText("", ""), View.DragShadowBuilder(card), id, 0)
                }
            }
            val up = KraftDialog.button(ui, "↑", primary = false) {
                if (index > 0) {
                    packs.add(index - 1, packs.removeAt(index))
                    onRender()
                }
            }.apply { isEnabled = index > 0; alpha = if (index > 0) 1f else 0.4f }
            val down = KraftDialog.button(ui, "↓", primary = false) {
                if (index + 1 < enabledCount) {
                    packs.add(index + 1, packs.removeAt(index))
                    onRender()
                }
            }.apply { isEnabled = index + 1 < enabledCount; alpha = if (index + 1 < enabledCount) 1f else 0.4f }
            controls.addView(drag, LinearLayout.LayoutParams(dp(42), dp(30)))
            controls.addView(up, LinearLayout.LayoutParams(dp(42), dp(30)).apply { marginStart = dp(4) })
            controls.addView(down, LinearLayout.LayoutParams(dp(42), dp(30)).apply { marginStart = dp(4) })
            card.addView(controls)
            card.setOnDragListener { _, event ->
                when (event.action) {
                    DragEvent.ACTION_DRAG_STARTED -> event.localState is String
                    DragEvent.ACTION_DROP -> {
                        val draggedId = event.localState as? String ?: return@setOnDragListener false
                        val from = packs.indexOfFirst { it.getString("id") == draggedId }
                        if (from in 0 until enabledCount && from != index) {
                            packs.add(index, packs.removeAt(from))
                            onRender()
                        }
                        true
                    }
                    else -> true
                }
            }
        }
        return card
    }
}
