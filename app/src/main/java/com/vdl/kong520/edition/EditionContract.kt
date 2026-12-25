package com.vdl.kong520.edition

import android.view.View
import com.vdl.kong520.app.StartupCoordinator

internal interface LoginHost {
    val view: View
    fun render(state: StartupCoordinator.State)
    fun resume()
    fun pause()
    fun close()
}
