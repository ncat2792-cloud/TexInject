package com.vdl.kong520.ui

import com.vdl.kong520.bridge.ChestStore
import org.json.JSONObject

internal data class FishingNotification(val message: String, val durationMs: Long)

internal object FishingNotifications {
    fun read(value: JSONObject): FishingNotification? = when (value.getString("notice")) {
        "none" -> null
        "reel" -> FishingNotification("检测到咬钩，已收竿 ${value.getLong("reels")} 次", KraftToast.SHORT_MS)
        "summary" -> FishingNotification(summary(value), KraftToast.LONG_MS)
        else -> error("未知的自动钓鱼通知")
    }

    private fun summary(value: JSONObject): String {
        val reason = value.getInt("reason")
        val title = when (reason) {
            3 -> "未手持鱼竿，自动钓鱼结束"
            2 -> "游戏会话改变，自动钓鱼结束"
            else -> "自动钓鱼结束"
        }
        val items = value.getJSONArray("items")
        val itemCount = items.length()
        val labels = (0 until minOf(itemCount, 5)).map { index ->
            val item = items.getJSONObject(index)
            val id = item.getString("name")
            val name = if (id.isEmpty()) "物品 #${item.getInt("runtimeId")}"
            else ChestStore.itemName(id, item.getInt("aux")).ifEmpty { id }
            "$name ×${item.getLong("count")}"
        }
        val detail = if (labels.isEmpty()) "无已记录的背包新增物品"
        else "背包新增：${labels.joinToString("，")}" + if (itemCount > 5) "等 $itemCount 种" else ""
        val incomplete = !value.getBoolean("inventoryReady") ||
            (!value.getBoolean("tracking") && reason == 2) || value.getBoolean("truncated")
        return buildString {
            append(title)
            append("\n本次收竿 ${value.getLong("reels")} 次；$detail")
            if (incomplete) append("（统计可能不完整）")
        }.take(600)
    }
}
