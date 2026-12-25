package com.vdl.kong520.ui

import android.app.Activity
import android.app.Dialog
import android.content.Context
import android.graphics.Typeface
import android.view.Gravity
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.Window
import android.widget.CheckBox
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.nativeData
import com.vdl.kong520.settings.SettingsStore
import org.json.JSONArray
import org.json.JSONObject

/**
 * Advanced resource control panel revealed by shaking the pack manager page.
 * Allows disabling any non-vanilla, non-managed pack (including network server packs).
 */
internal object PackLoadedControlDialog {
    private data class PackRow(
        val name: String,
        val path: String,
        val key: String,
        val category: String,
        val vanilla: Boolean,
        val managed: Boolean,
        val network: Boolean
    )

    fun show(
        activity: Activity,
        ui: Context,
        reloadInstalled: Boolean,
        onApplyAndReload: () -> Unit,
        onMessage: (String) -> Unit
    ): Dialog? {
        val settings = SettingsStore.open(activity)
        val savedKeys = settings.packExclusions.toMutableSet()
        val savedMeta = settings.packExclusionMeta
        var blockNetwork = settings.blockNetworkPacks
        val snapshot = try {
            nativeData(Native.query("game", "loadedPacks"))
        } catch (error: NativeFailure) {
            onMessage(error.message ?: "无法读取当前加载的资源栈")
            null
        }
        val loaded = mutableListOf<PackRow>()
        if (snapshot != null && snapshot.optBoolean("ready", false)) {
            blockNetwork = snapshot.optBoolean("blockNetworkPacks", blockNetwork)
            val entries = snapshot.optJSONArray("entries") ?: JSONArray()
            for (index in 0 until entries.length()) {
                val entry = entries.getJSONObject(index)
                val row = PackRow(
                    name = entry.optString("name", "资源包 #${index + 1}"),
                    path = entry.optString("path", ""),
                    key = entry.optString("key", ""),
                    category = entry.optString("category", "other"),
                    vanilla = entry.optBoolean("vanilla", false),
                    managed = entry.optBoolean("managed", false),
                    network = entry.optBoolean("network", false)
                )
                loaded += row
                if (row.key.isNotEmpty() && !savedMeta.has(row.key)) {
                    savedMeta.put(row.key, JSONObject()
                        .put("name", row.name)
                        .put("path", row.path)
                        .put("category", row.category)
                        .put("network", row.network))
                }
            }
        }
        val dialog = Dialog(ui).apply { requestWindowFeature(Window.FEATURE_NO_TITLE) }
        val dp = { v: Int -> KraftKit.dp(ui, v) }
        val root = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(16), dp(20), dp(14))
            background = KraftKit.modalSurface(ui, seed = 431L)
        }
        root.addView(TextView(ui).apply {
            text = "全部加载资源控制"
            textSize = 18f
            typeface = Typeface.create(Typeface.SERIF, Typeface.BOLD)
            setTextColor(KraftKit.ink(ui))
        })
        root.addView(TextView(ui).apply {
            text = "高级模式：勾选表示允许加载，取消勾选表示禁止加载。可一键禁用网络游戏资源包（packcache）。"
            textSize = 11.5f
            setTextColor(KraftKit.inkSecondary(ui))
            setPadding(0, dp(3), 0, dp(6))
        })
        root.addView(KraftKit.giltRule(ui), LinearLayout.LayoutParams(MATCH_PARENT, dp(1).coerceAtLeast(1)).apply {
            bottomMargin = dp(8)
        })

        val networkSwitch = CheckBox(ui).apply {
            text = "禁用全部网络游戏资源包（packcache）"
            textSize = 13.5f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(KraftKit.vermilion(ui))
            KraftKit.styleCheckBox(this)
            isChecked = blockNetwork
            setOnCheckedChangeListener { _, checked -> blockNetwork = checked }
        }
        root.addView(LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            background = KraftSurface(ui, KraftSurface.Role.CARD, deckled = false, seed = 433L)
            setPadding(dp(10), dp(6), dp(10), dp(6))
            addView(networkSwitch)
            addView(TextView(ui).apply {
                text = "开启后将自动跳过所有网络服下发的 packcache 资源包（保留原版基础与本模块管理资源包）。"
                textSize = 10.5f
                setTextColor(KraftKit.inkSecondary(ui))
                setPadding(dp(28), 0, 0, dp(2))
            })
        }, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { bottomMargin = dp(8) })

        val list = LinearLayout(ui).apply { orientation = LinearLayout.VERTICAL }
        val loadedKeys = loaded.map { it.key }.toSet()

        fun addPackCard(row: PackRow, active: Boolean) {
            val card = LinearLayout(ui).apply {
                orientation = LinearLayout.VERTICAL
                background = KraftSurface(ui, KraftSurface.Role.CARD, deckled = false, seed = 439L)
                setPadding(dp(10), dp(6), dp(10), dp(6))
            }
            val editable = row.key.isNotEmpty() && !row.vanilla && !row.managed
            if (editable) {
                card.addView(CheckBox(ui).apply {
                    text = row.name
                    textSize = 13f
                    setTextColor(KraftKit.ink(ui))
                    KraftKit.styleCheckBox(this)
                    isChecked = row.key !in savedKeys && !(blockNetwork && row.network)
                    setOnCheckedChangeListener { _, enabled ->
                        if (enabled) savedKeys.remove(row.key)
                        else {
                            savedKeys.add(row.key)
                            savedMeta.put(row.key, JSONObject()
                                .put("name", row.name)
                                .put("path", row.path)
                                .put("category", row.category)
                                .put("network", row.network))
                        }
                    }
                })
            } else {
                card.addView(TextView(ui).apply {
                    text = row.name + if (row.vanilla) "（原版基础 · 必选）" else "（本模块管理 · 请在主列表调整）"
                    textSize = 13f
                    typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                    setTextColor(KraftKit.ink(ui))
                })
            }
            val tag = categoryLabel(row.category, row.network)
            val stateHint = if (!active) " · 已保存停用（当前未加载）" else ""
            card.addView(TextView(ui).apply {
                text = "$tag$stateHint\n${row.path.ifBlank { row.key.ifBlank { "游戏未公开路径" } }}"
                textSize = 10.5f
                setTextColor(KraftKit.inkSecondary(ui))
                setTextIsSelectable(true)
                setPadding(dp(if (editable) 28 else 0), dp(1), 0, 0)
            })
            list.addView(card, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { bottomMargin = dp(6) })
        }

        if (loaded.isEmpty()) {
            list.addView(TextView(ui).apply {
                text = "当前游戏资源栈尚未就绪，可先设置「禁用全部网络游戏资源包」或管理下方已保存的停用项。"
                textSize = 12f
                setTextColor(KraftKit.inkSecondary(ui))
                setPadding(0, dp(4), 0, dp(6))
            })
        } else {
            list.addView(TextView(ui).apply {
                text = "已加载 ${loaded.size} 个资源包 · 按实际优先级排列"
                textSize = 13f
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                setTextColor(KraftKit.ink(ui))
                setPadding(0, dp(2), 0, dp(6))
            })
            loaded.forEach { addPackCard(it, active = true) }
        }

        val inactive = savedKeys.filter { it !in loadedKeys }
        if (inactive.isNotEmpty()) {
            list.addView(TextView(ui).apply {
                text = "已保存的停用项（${inactive.size}）"
                textSize = 13f
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                setTextColor(KraftKit.ink(ui))
                setPadding(0, dp(8), 0, dp(6))
            })
            inactive.forEach { key ->
                val meta = savedMeta.optJSONObject(key)
                addPackCard(
                    PackRow(
                        name = meta?.optString("name", key) ?: key,
                        path = meta?.optString("path", key.removePrefix("path:")) ?: key.removePrefix("path:"),
                        key = key,
                        category = meta?.optString("category", "other") ?: "other",
                        vanilla = false,
                        managed = false,
                        network = meta?.optBoolean("network", false) ?: false
                    ),
                    active = false
                )
            }
        }

        root.addView(KraftKit.scrollView(ui).apply { addView(list) },
            LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f))

        fun commit(reloadNow: Boolean) {
            val cleanedMeta = JSONObject()
            savedKeys.forEach { key ->
                savedMeta.optJSONObject(key)?.let { cleanedMeta.put(key, it) }
            }
            settings.savePackExclusions(savedKeys, blockNetwork, cleanedMeta)
            val payload = JSONObject()
                .put("keys", JSONArray(savedKeys.toList()))
                .put("blockNetworkPacks", blockNetwork)
            try {
                nativeData(Native.action("library", "setExclusions", payload.toString()))
                dialog.dismiss()
                if (reloadNow) onApplyAndReload()
                else onMessage("已保存禁用设置，下次启动或重载时生效")
            } catch (error: NativeFailure) {
                onMessage(error.message ?: "保存禁用设置失败")
            }
        }

        val footer = LinearLayout(ui).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.END or Gravity.CENTER_VERTICAL
            setPadding(0, dp(10), 0, 0)
        }
        footer.addView(KraftDialog.button(ui, "返回", primary = false) { dialog.dismiss() })
        footer.addView(KraftDialog.button(ui, "保存", primary = !reloadInstalled) { commit(false) },
            LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { marginStart = dp(8) })
        if (reloadInstalled) {
            footer.addView(KraftDialog.button(ui, "保存并立即重载", primary = true) { commit(true) },
                LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply { marginStart = dp(8) })
        }
        root.addView(footer, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))

        dialog.setContentView(root)
        dialog.show()
        val dm = ui.resources.displayMetrics
        dialog.window?.apply {
            setBackgroundDrawableResource(android.R.color.transparent)
            setLayout(minOf(dp(720), (dm.widthPixels * 0.92f).toInt()),
                minOf(dp(500), (dm.heightPixels * 0.90f).toInt()))
        }
        return dialog
    }

    private fun categoryLabel(category: String, network: Boolean): String = when {
        network || category == "network" || category == "networkUnknown" -> "网络游戏资源包（packcache）"
        category == "updates" -> "网易热更新 · resource_packs"
        category == "client" -> "网易热更新 · netease_client_packs"
        category == "bundled" -> "网易客户端内置材质"
        category == "managed" -> "本模块资源包"
        category == "vanilla" -> "原版基础资源包"
        category == "global" -> "全局资源包"
        else -> "其他游戏资源包"
    }
}
