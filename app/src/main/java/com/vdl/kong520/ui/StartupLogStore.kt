package com.vdl.kong520.ui

import android.os.Handler
import android.os.Looper
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.NativeHost
import com.vdl.kong520.bridge.nativeData
import org.json.JSONObject
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.concurrent.CopyOnWriteArrayList

/** Shared structured launch log merging pre-game module steps and native host startup logs. */
internal object StartupLogStore {
    data class Entry(
        val id: Long,
        val timestampMs: Long,
        val source: String,
        val error: Boolean,
        val message: String
    )

    private const val MAX_ENTRIES = 256
    private val main = Handler(Looper.getMainLooper())
    private val lock = Any()
    private val entries = ArrayDeque<Entry>(MAX_ENTRIES)
    private val listeners = CopyOnWriteArrayList<() -> Unit>()
    private var nextId = 0L
    private var lastNativeSequence = 0L

    fun record(message: String, error: Boolean = false, source: String = "模块") {
        val text = message.trim()
        if (text.isEmpty()) return
        synchronized(lock) {
            if (entries.size >= MAX_ENTRIES) entries.removeFirst()
            entries.addLast(Entry(++nextId, System.currentTimeMillis(), source, error, text))
        }
        notifyListeners()
    }

    fun ingestNativeLogs(): Boolean {
        if (!NativeHost.initialized) return false
        val since = synchronized(lock) { lastNativeSequence }
        val data = try {
            nativeData(Native.action("startup", "logs", JSONObject().put("since", since).toString()))
        } catch (_: NativeFailure) {
            return false
        }
        val rows = data.getJSONArray("logs")
        if (rows.length() == 0) return false
        var added = false
        synchronized(lock) {
            for (index in 0 until rows.length()) {
                val item = rows.getJSONObject(index)
                val seq = item.getLong("seq")
                if (seq <= lastNativeSequence) continue
                lastNativeSequence = seq
                val msg = item.getString("msg").trim()
                if (msg.isEmpty()) continue
                if (entries.size >= MAX_ENTRIES) entries.removeFirst()
                entries.addLast(Entry(++nextId, item.getLong("ts"), "宿主", item.getBoolean("err"), msg))
                added = true
            }
        }
        if (added) notifyListeners()
        return added
    }

    fun snapshot(): List<Entry> = synchronized(lock) { entries.toList() }

    fun errorCount(): Int = synchronized(lock) { entries.count { it.error } }

    fun formatForClipboard(errorsOnly: Boolean = false): String {
        val formatter = SimpleDateFormat("HH:mm:ss", Locale.US)
        return snapshot().asSequence().filter { !errorsOnly || it.error }.joinToString("\n") { entry ->
            val tag = if (entry.error) "ERR" else "INF"
            "[${formatter.format(Date(entry.timestampMs))}] [$tag/${entry.source}] ${entry.message}"
        }
    }

    fun addListener(listener: () -> Unit) { listeners.addIfAbsent(listener) }
    fun removeListener(listener: () -> Unit) { listeners.remove(listener) }

    private fun notifyListeners() {
        if (listeners.isEmpty()) return
        if (Looper.myLooper() == Looper.getMainLooper()) listeners.forEach { it() }
        else main.post { listeners.forEach { it() } }
    }
}
