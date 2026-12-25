package com.vdl.kong520.web

import android.annotation.SuppressLint
import android.app.Activity
import android.graphics.Color
import android.net.http.SslError
import android.util.Log
import android.view.View
import android.view.ViewGroup
import android.webkit.ConsoleMessage
import android.webkit.CookieManager
import android.webkit.JsPromptResult
import android.webkit.JsResult
import android.webkit.SslErrorHandler
import android.webkit.WebChromeClient
import android.webkit.WebResourceError
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import com.vdl.kong520.ui.ModuleAppearance

@SuppressLint("SetJavaScriptEnabled")
internal class WebPage(
    private val activity: Activity,
    url: String,
    createBridge: (WebPolicy) -> JsBridge,
    private val ready: () -> Unit,
    private val failed: (String) -> Unit,
    private val changed: () -> Unit = {},
    private val subContainer: Boolean = false
) {
    val view = WebView(activity)
    val policy: WebPolicy = WebPolicy(url) { redirect ->
        view.post {
            if (!closed) policy.acceptRedirect(redirect)?.let(view::loadUrl)
        }
    }
    private val bridge = createBridge(policy)
    private var closed = false

    init {
        view.setLayerType(View.LAYER_TYPE_HARDWARE, null)
        view.setBackgroundColor(Color.TRANSPARENT)
        view.isVerticalScrollBarEnabled = false
        view.isHorizontalScrollBarEnabled = false
        view.overScrollMode = View.OVER_SCROLL_NEVER
        view.settings.apply {
            javaScriptEnabled = true
            domStorageEnabled = true
            databaseEnabled = true
            allowFileAccess = false
            allowContentAccess = false
            @Suppress("DEPRECATION")
            allowFileAccessFromFileURLs = false
            @Suppress("DEPRECATION")
            allowUniversalAccessFromFileURLs = false
            loadsImagesAutomatically = true
            javaScriptCanOpenWindowsAutomatically = true
            useWideViewPort = true
            loadWithOverviewMode = true
            mediaPlaybackRequiresUserGesture = false
            userAgentString = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36"
            cacheMode = WebSettings.LOAD_NO_CACHE
            mixedContentMode = WebSettings.MIXED_CONTENT_NEVER_ALLOW
        }
        CookieManager.getInstance().apply {
            setAcceptCookie(true)
            setAcceptThirdPartyCookies(view, false)
        }
        view.clearCache(true)
        view.addJavascriptInterface(bridge, "JsBridge")
        ModuleAppearance.observe(view) {
            if (!closed && view.url?.let(policy::isLoaded) == true) ModuleAppearance.applyWeb(view)
        }
        view.webViewClient = object : WebViewClient() {
            override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest): Boolean {
                val target = request.url.toString()
                return !policy.permits(target) || (request.isForMainFrame && !policy.beginNavigation(target))
            }

            override fun shouldInterceptRequest(view: WebView, request: WebResourceRequest): WebResourceResponse? =
                policy.intercept(request)

            override fun onPageFinished(view: WebView, url: String) {
                if (closed || !policy.isLoaded(url)) return
                ModuleAppearance.applyWeb(view)
                if (subContainer) view.evaluateJavascript("""
                    (() => {
                      window.onerror = function(msg, url, line, col, error) {
                        SubJsBridge.log('JS Error: ' + msg + ' at ' + url + ':' + line);
                        return false;
                      };
                      document.addEventListener('touchstart', function(e) {
                        if (e.touches.length > 0) e.touches[0].target.style.webkitTouchCallout = 'none';
                      }, {passive: false});
                      document.body.style.webkitTouchCallout = 'none';
                      document.body.style.webkitUserSelect = 'none';
                      console.log('Sub container ready');
                    })()
                """.trimIndent(), null)
                changed()
                ready()
            }

            override fun onPageStarted(view: WebView, url: String, favicon: android.graphics.Bitmap?) {
                if (!closed) changed()
            }

            override fun onReceivedHttpError(view: WebView, request: WebResourceRequest, response: WebResourceResponse) {
                if (!closed && request.isForMainFrame && policy.isCurrent(request.url.toString())) {
                    failed("HTTP ${response.statusCode}")
                }
            }

            override fun onReceivedError(view: WebView, request: WebResourceRequest, error: WebResourceError) {
                if (!closed && request.isForMainFrame && policy.isCurrent(request.url.toString())) {
                    failed("WebView ${error.errorCode}")
                }
            }

            override fun onReceivedSslError(view: WebView, handler: SslErrorHandler, error: SslError) {
                handler.cancel()
                if (!closed && policy.isCurrent(error.url)) failed("SSL ${error.primaryError}")
            }
        }
        view.webChromeClient = object : WebChromeClient() {
            override fun onConsoleMessage(message: ConsoleMessage): Boolean {
                Log.d("InfiniteTexture", "JS [${message.messageLevel()}] ${message.message()}")
                return true
            }

            override fun onJsAlert(view: WebView, url: String, message: String, result: JsResult): Boolean {
                KraftJsDialogs.alert(activity, message, result)
                return true
            }

            override fun onJsConfirm(view: WebView, url: String, message: String, result: JsResult): Boolean {
                KraftJsDialogs.confirm(activity, "网页确认", message, result)
                return true
            }

            override fun onJsPrompt(view: WebView, url: String, message: String, defaultValue: String?,
                result: JsPromptResult): Boolean {
                KraftJsDialogs.prompt(activity, message, defaultValue, result)
                return true
            }

            override fun onJsBeforeUnload(view: WebView, url: String, message: String, result: JsResult): Boolean {
                KraftJsDialogs.confirm(activity, "离开页面", message, result)
                return true
            }
        }
    }

    fun load(url: String) {
        if (policy.beginNavigation(url)) view.loadUrl(url)
    }

    fun close() {
        closed = true
        policy.invalidate()
        bridge.detach()
        view.stopLoading()
        (view.parent as? ViewGroup)?.removeView(view)
        view.removeJavascriptInterface("JsBridge")
        view.removeJavascriptInterface("SubJsBridge")
        view.destroy()
    }
}
