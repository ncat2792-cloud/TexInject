package com.vdl.kong520.ui

import android.app.Activity
import android.content.Context
import android.content.res.Configuration
import android.content.res.Resources
import android.util.DisplayMetrics
import android.view.ContextThemeWrapper
import kotlin.math.floor
import kotlin.math.max
import kotlin.math.min

/**
 * Screen-proportional UI context for module panels.
 *
 * Panels are authored in design units (written with the usual dp / sp calls). The returned context
 * overrides density so one unit equals a pixel count derived only from the real screen size, and pins
 * fontScale to 1. Panels, option rows and text therefore keep identical proportions on every device,
 * independent of the device dpi and the system font size setting.
 */
internal object KraftScale {
    /** The long screen edge always holds at least this many design units. */
    private const val DESIGN_LONG_UNITS = 860f
    /** The short screen edge always holds at least this many design units. */
    private const val DESIGN_SHORT_UNITS = 390f

    fun context(activity: Activity): Context {
        val metrics = activity.resources.displayMetrics
        return ScaledContext(activity, overrideFor(metrics))
    }

    /** Pixels per design unit for the given screen; the design canvas always fits inside the screen. */
    fun unitPixels(widthPixels: Int, heightPixels: Int): Float {
        val longEdge = max(widthPixels, heightPixels).toFloat()
        val shortEdge = min(widthPixels, heightPixels).toFloat()
        return min(longEdge / DESIGN_LONG_UNITS, shortEdge / DESIGN_SHORT_UNITS)
    }

    private fun overrideFor(metrics: DisplayMetrics): Configuration {
        val unit = unitPixels(metrics.widthPixels, metrics.heightPixels)
        // Round down so the design canvas never exceeds the screen.
        val densityDpi = floor(unit * DisplayMetrics.DENSITY_DEFAULT).toInt()
        check(densityDpi > 0)
        val density = densityDpi.toFloat() / DisplayMetrics.DENSITY_DEFAULT
        val widthUnits = (metrics.widthPixels / density).toInt()
        val heightUnits = (metrics.heightPixels / density).toInt()
        return Configuration().apply {
            this.densityDpi = densityDpi
            fontScale = 1f
            screenWidthDp = widthUnits
            screenHeightDp = heightUnits
            smallestScreenWidthDp = min(widthUnits, heightUnits)
        }
    }

    /**
     * Activity-backed wrapper: window tokens and system services still resolve through the activity,
     * while resources (and every theme dimension) use the overridden density.
     */
    private class ScaledContext(activity: Activity, override: Configuration) : ContextThemeWrapper(activity, 0) {
        init {
            applyOverrideConfiguration(override)
        }

        // Keep the activity theme copied onto the scaled resources instead of a platform default theme.
        override fun onApplyThemeResource(theme: Resources.Theme, resid: Int, first: Boolean) = Unit
    }
}
