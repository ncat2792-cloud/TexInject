package com.vdl.kong520.ui

import android.app.Activity
import android.app.Dialog
import android.os.Handler
import android.os.Looper
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.feature.FeatureRegistry
import java.util.concurrent.Executor

internal class ChestPagerController(
    private val activity: Activity,
    private val worker: Executor,
    private val show: (Dialog) -> Unit,
    private val failure: (String) -> Unit
) {
    private val main = Handler(Looper.getMainLooper())
    private var resumed = false
    private var reading = false
    private var session = "0"
    private var panel: ChestPagerPanel? = null
    private val poll = Runnable { observe() }

    fun open(enableIfDisabled: Boolean = false) {
        if (enableIfDisabled) {
            worker.execute {
                try {
                    val state = FeatureRegistry.query("chestPager")
                    if (!state.getBoolean("enabled")) FeatureRegistry.toggle("chestPager")
                } catch (error: NativeFailure) {
                    main.post { failure(requireNotNull(error.message)) }
                }
            }
        }
        if (panel?.isShowing == true) return
        val next = ChestPagerPanel(activity, worker)
        panel = next
        show(next)
    }

    fun resume() {
        resumed = true
        observe()
    }

    fun pause() {
        resumed = false
        main.removeCallbacks(poll)
        panel?.dismiss()
        panel = null
    }

    private fun observe() {
        if (!resumed || reading) return
        reading = true
        worker.execute {
            try {
                val state = FeatureRegistry.query("chestPager")
                val current = state.getString("session")
                main.post {
                    reading = false
                    if (!resumed) return@post
                    if (current != "0" && current != session) open()
                    session = current
                    main.postDelayed(poll, POLL_MS)
                }
            } catch (error: NativeFailure) {
                main.post {
                    reading = false
                    if (!resumed) return@post
                    failure(requireNotNull(error.message))
                }
            }
        }
    }

    private companion object { const val POLL_MS = 350L }
}
