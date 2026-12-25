package com.vdl.kong520.ui

import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ColorFilter
import android.graphics.PixelFormat
import android.graphics.PorterDuff
import android.graphics.drawable.Drawable
import android.view.SurfaceView
import android.view.View
import android.view.ViewGroup

/** Punches a transparent hole through a hardware-layered Android card so Minecraft's native item renders through. */
internal class NativeItemAperture : Drawable() {
    override fun draw(canvas: Canvas) {
        val saved = canvas.save()
        canvas.clipRect(bounds)
        canvas.drawColor(Color.TRANSPARENT, PorterDuff.Mode.CLEAR)
        canvas.restoreToCount(saved)
    }

    override fun setAlpha(alpha: Int) = Unit
    override fun setColorFilter(filter: ColorFilter?) = Unit

    @Deprecated("Deprecated in Java")
    override fun getOpacity(): Int = PixelFormat.TRANSLUCENT
}

internal fun findGameSurfaceView(root: View?): SurfaceView? {
    if (root is SurfaceView && root.isShown && root.holder.surface.isValid) return root
    if (root !is ViewGroup) return null
    for (index in 0 until root.childCount) {
        findGameSurfaceView(root.getChildAt(index))?.let { return it }
    }
    return null
}

internal data class NormalizedRect(val x: Float, val y: Float, val width: Float, val height: Float)

internal fun normalizedToSurface(
    view: View,
    surface: SurfaceView,
    viewport: View,
    surfacePos: IntArray,
    viewPos: IntArray,
    viewportPos: IntArray
): NormalizedRect? {
    val sw = surface.width
    val sh = surface.height
    if (sw <= 0 || sh <= 0 || !view.isShown) return null
    val contentW = view.width - view.paddingLeft - view.paddingRight
    val contentH = view.height - view.paddingTop - view.paddingBottom
    if (contentW <= 0 || contentH <= 0) return null
    view.getLocationOnScreen(viewPos)
    viewport.getLocationOnScreen(viewportPos)
    val left = viewPos[0] + view.paddingLeft
    val top = viewPos[1] + view.paddingTop
    val right = left + contentW
    val bottom = top + contentH
    if (left < surfacePos[0] || top < surfacePos[1] || right > surfacePos[0] + sw || bottom > surfacePos[1] + sh)
        return null
    if (left < viewportPos[0] || top < viewportPos[1] ||
        right > viewportPos[0] + viewport.width || bottom > viewportPos[1] + viewport.height)
        return null
    return NormalizedRect(
        (left - surfacePos[0]).toFloat() / sw.toFloat(),
        (top - surfacePos[1]).toFloat() / sh.toFloat(),
        contentW.toFloat() / sw.toFloat(),
        contentH.toFloat() / sh.toFloat()
    )
}
