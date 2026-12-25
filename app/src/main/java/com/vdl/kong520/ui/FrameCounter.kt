package com.vdl.kong520.ui

/** Counts Android Choreographer callbacks using the legacy one-second interval. */
internal class FrameCounter {
    private var previous = 0L
    private var frames = 0

    fun frame(timeNanos: Long): Int? {
        if (previous == 0L) previous = timeNanos
        val elapsed = timeNanos - previous
        var value: Int? = null
        if (elapsed >= 1_000_000_000L) {
            value = (frames * 1_000_000_000f / elapsed).toInt()
            frames = 0
            previous = timeNanos
        }
        frames++
        return value
    }
}
