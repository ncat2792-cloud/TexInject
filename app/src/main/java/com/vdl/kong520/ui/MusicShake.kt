package com.vdl.kong520.ui

internal class MusicShake {
    private var count = 0
    private var first = 0L
    private var lastEvent = 0L
    private var lastTrigger = 0L

    fun accept(force: Float, now: Long): Boolean {
        if (force <= 2.8f || now - lastEvent < 150) return false
        lastEvent = now
        if (first == 0L || now - first > 1000) {
            first = now
            count = 1
        } else count++
        if (count < 3) return false
        count = 0
        first = 0L
        if (now - lastTrigger <= 1500) return false
        lastTrigger = now
        return true
    }
}
