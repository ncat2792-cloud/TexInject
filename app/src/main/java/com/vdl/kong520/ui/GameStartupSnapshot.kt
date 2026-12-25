package com.vdl.kong520.ui

import org.json.JSONObject

internal data class GameStartupSnapshot(
    val ready: Boolean,
    val cocosReady: Boolean,
    val stage: Int,
    val progress: Int,
    val patchState: String,
    val statusMessage: String,
    val downloadPercent: Int,
    val downloadBytesPerSecond: Long,
    val downloadCurrentBytes: Long,
    val downloadTotalBytes: Long,
    val failed: Boolean,
    val officialUiVisible: Boolean,
    val enteredHall: Boolean,
    val originalUi: Boolean
) {
    val shouldDismissPermanently: Boolean get() = enteredHall || originalUi

    fun speedText(): String {
        val bps = downloadBytesPerSecond
        if (bps <= 0L) return ""
        if (bps < 1024L) return "$bps B/s"
        val unit = if (bps >= 1024L * 1024L) 1024L * 1024L else 1024L
        val suffix = if (unit > 1024L) "MiB/s" else "KiB/s"
        val tenths = (bps * 10L + unit / 2L) / unit
        return "${tenths / 10}.${tenths % 10} $suffix"
    }

    companion object {
        fun from(json: JSONObject): GameStartupSnapshot? {
            if (!json.optBoolean("ready", false)) return null
            return GameStartupSnapshot(
                ready = true,
                cocosReady = json.optBoolean("cocosReady", false),
                stage = json.optInt("stage", 0),
                progress = json.optInt("progress", 0),
                patchState = json.optString("patchState", "idle"),
                statusMessage = json.optString("statusMessage", "正在启动游戏…"),
                downloadPercent = json.optInt("downloadPercent", -1),
                downloadBytesPerSecond = json.optLong("downloadBytesPerSecond", -1L),
                downloadCurrentBytes = json.optLong("downloadCurrentBytes", -1L),
                downloadTotalBytes = json.optLong("downloadTotalBytes", -1L),
                failed = json.optBoolean("failed", false),
                officialUiVisible = json.optBoolean("officialUiVisible", false),
                enteredHall = json.optBoolean("enteredHall", false),
                originalUi = json.optBoolean("originalUi", false)
            )
        }
    }
}
