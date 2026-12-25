package com.vdl.kong520.ui

import android.content.Context
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager

/** Detect a pair of opposing impulses to unlock the advanced loaded-pack control panel. */
internal class PackPageShake(context: Context, private val onReveal: () -> Unit) : SensorEventListener {
    private val manager = context.getSystemService(Context.SENSOR_SERVICE) as? SensorManager
    private val sensor = manager?.getDefaultSensor(Sensor.TYPE_ACCELEROMETER)
    private var listening = false
    private var lastTimestampNs = 0L
    private var impulseTimestampNs = 0L
    private val gravity = FloatArray(3)
    private val firstImpulse = FloatArray(3)

    fun listen(enabled: Boolean) {
        if (enabled == listening || sensor == null) return
        if (enabled) {
            listening = manager?.registerListener(this, sensor, SensorManager.SENSOR_DELAY_GAME) == true
        } else {
            manager?.unregisterListener(this)
            listening = false
        }
        lastTimestampNs = 0L
        impulseTimestampNs = 0L
    }

    override fun onSensorChanged(event: SensorEvent) {
        if (listening && detectPair(event.timestamp, event.values)) {
            onReveal()
        }
    }

    override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) = Unit

    private fun detectPair(timeNs: Long, values: FloatArray): Boolean {
        if (lastTimestampNs == 0L || timeNs - lastTimestampNs > 500_000_000L) {
            values.copyInto(gravity, endIndex = 3)
            lastTimestampNs = timeNs
            impulseTimestampNs = 0L
            return false
        }
        val dt = (timeNs - lastTimestampNs) / 1e9f
        lastTimestampNs = timeNs
        var energy = 0f
        var dot = 0f
        val alpha = dt / (0.3f + dt)
        for (axis in 0..2) {
            gravity[axis] += (values[axis] - gravity[axis]) * alpha
            val accel = values[axis] - gravity[axis]
            energy += accel * accel
            dot += accel * firstImpulse[axis]
        }
        if (energy < 144f) return false
        val ageNs = timeNs - impulseTimestampNs
        if (impulseTimestampNs != 0L && ageNs in 50_000_000L..550_000_000L && dot < -72f) {
            return true
        }
        if (impulseTimestampNs == 0L || ageNs > 550_000_000L) {
            for (axis in 0..2) {
                firstImpulse[axis] = values[axis] - gravity[axis]
            }
            impulseTimestampNs = timeNs
        }
        return false
    }
}
