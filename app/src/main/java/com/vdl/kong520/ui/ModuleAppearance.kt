package com.vdl.kong520.ui

import android.app.Activity
import android.app.Dialog
import android.content.ComponentCallbacks
import android.content.Context
import android.content.res.Configuration
import android.graphics.Color
import android.graphics.drawable.ColorDrawable
import android.view.Gravity
import android.view.View
import android.view.Window
import android.webkit.WebView
import android.widget.LinearLayout
import android.widget.TextView
import com.vdl.kong520.settings.SettingsStore

internal object ModuleAppearance {
    private enum class Mode(val label: String) {
        LIGHT("原浆牛皮纸（日间）"), DARK("炭熏牛皮纸（夜间）"), SYSTEM("跟随系统")
    }

    private var initialized = false
    private var mode = Mode.LIGHT
    private var systemDark = false
    private var dark = false
    private val listeners = mutableSetOf<() -> Unit>()

    private fun bind(context: Context) {
        if (initialized) return
        val app = context.applicationContext
        val saved = SettingsStore.open(app).appearance
        mode = Mode.entries.find { it.name == saved } ?: Mode.LIGHT
        systemDark = night(app.resources.configuration)
        dark = effective()
        app.registerComponentCallbacks(object : ComponentCallbacks {
            override fun onConfigurationChanged(configuration: Configuration) {
                systemDark = night(configuration)
                if (dark != effective()) publish()
            }
            @Deprecated("ComponentCallbacks API")
            override fun onLowMemory() = Unit
        })
        initialized = true
    }

    private fun night(configuration: Configuration) =
        configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK == Configuration.UI_MODE_NIGHT_YES

    private fun effective() = mode == Mode.DARK || mode == Mode.SYSTEM && systemDark

    private fun publish() {
        dark = effective()
        listeners.toList().forEach { it() }
    }

    fun isDark(context: Context): Boolean {
        bind(context)
        return dark
    }

    fun toggleDayNight(context: Context) {
        bind(context)
        mode = if (dark) Mode.LIGHT else Mode.DARK
        SettingsStore.open(context.applicationContext).setAppearance(mode.name)
        publish()
    }

    fun observe(view: View, refresh: () -> Unit) {
        bind(view.context)
        view.addOnAttachStateChangeListener(object : View.OnAttachStateChangeListener {
            override fun onViewAttachedToWindow(view: View) {
                listeners.add(refresh)
                refresh()
            }
            override fun onViewDetachedFromWindow(view: View) {
                listeners.remove(refresh)
            }
        })
        if (view.isAttachedToWindow) {
            listeners.add(refresh)
            refresh()
        }
    }

    fun applyWeb(view: WebView) {
        val scheme = if (isDark(view.context)) "dark" else "light"
        view.evaluateJavascript("""
            (() => {
              const root = document.documentElement;
              root.dataset.infiniteczTheme = '$scheme';
              root.style.colorScheme = '$scheme';
              let css = document.getElementById('infinitecz-appearance');
              if (!css) {
                css = document.createElement('style');
                css.id = 'infinitecz-appearance';
                css.textContent = ':root[data-infinitecz-theme="dark"]{--infinitecz-surface:#31261e;--infinitecz-text:#eedfc8;--infinitecz-accent:#c85c47;--infinitecz-border:#66503d} :root[data-infinitecz-theme="light"]{--infinitecz-surface:#d0b080;--infinitecz-text:#2b1d12;--infinitecz-accent:#9e3326;--infinitecz-border:#7a5a3a} :where(html[data-infinitecz-theme="dark"]){background-color:var(--infinitecz-surface);color:var(--infinitecz-text);accent-color:var(--infinitecz-accent)}';
                (document.head || root).appendChild(css);
              }
              window.dispatchEvent(new CustomEvent('infinitecz-themechange', {detail:'$scheme'}));
            })()
        """.trimIndent(), null)
    }

    fun showSelector(activity: Activity): Dialog {
        val ui = KraftScale.context(activity)
        bind(ui)
        fun dp(value: Int) = (value * ui.resources.displayMetrics.density + 0.5f).toInt()
        val dialog = Dialog(ui)
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE)
        dialog.setOwnerActivity(activity)
        val content = LinearLayout(ui).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(16), dp(12), dp(16), dp(16))
        }
        ModuleAppearance.observe(content) {
            content.removeAllViews()
            content.background = KraftKit.modalSurface(ui, seed = 131L)
            content.addView(TextView(ui).apply {
                text = "纸张外观"
                textSize = 17.5f
                typeface = android.graphics.Typeface.create(android.graphics.Typeface.SERIF, android.graphics.Typeface.BOLD)
                setTextColor(KraftKit.ink(ui))
            })
            content.addView(KraftKit.giltRule(ui), LinearLayout.LayoutParams(-1, dp(2)).apply {
                topMargin = dp(6); bottomMargin = dp(4)
            })
            Mode.entries.forEach { choice ->
                content.addView(TextView(ui).apply {
                    text = if (mode == choice) "✓  ${choice.label}" else choice.label
                    textSize = 13.5f
                    gravity = Gravity.CENTER_VERTICAL
                    setPadding(dp(16), 0, dp(16), 0)
                    minHeight = dp(46)
                    background = KraftKit.secondaryButton(ui)
                    setTextColor(if (mode == choice) KraftKit.vermilion(ui) else KraftKit.ink(ui))
                    KraftKit.bindPressFeedback(this)
                    setOnClickListener {
                        mode = choice
                        SettingsStore.open(ui).setAppearance(choice.name)
                        publish()
                        dialog.dismiss()
                    }
                }, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dp(6) })
            }
        }
        dialog.setContentView(content)
        dialog.show()
        dialog.window!!.apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            setLayout(minOf(activity.window.decorView.width - dp(16), dp(288)).coerceAtLeast(dp(120)), -2)
        }
        return dialog
    }
}
