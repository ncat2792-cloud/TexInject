package com.vdl.kong520.web

import android.util.Base64
import android.util.Log
import android.net.Uri
import android.webkit.CookieManager
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebView
import android.webkit.WebViewClient
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.nativeData
import org.json.JSONObject
import java.io.ByteArrayInputStream

/** Music page GET requests use the native client inside either host mode. */
internal class MusicWebClient(seed: String, private val pageReady: (WebView) -> Unit = {}) : WebViewClient() {
    private class Navigation(val url: String, val redirects: Int = 0)
    private val lock = Any()
    private var navigation = Navigation(checkNotNull(TrustedWebOrigin.musicDocumentIdentity(seed)))
    private var closed = false
    internal val ticket = nativeData(Native.action("web", "openMusic", "{}")).getString("ticket")

    override fun onPageFinished(view: WebView, url: String) {
        if (!synchronized(lock) { closed }) pageReady(view)
    }

    override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest): Boolean {
        if (request.isForMainFrame) synchronized(lock) {
            val url = request.url.toString()
            navigation = Navigation(TrustedWebOrigin.musicDocumentIdentity(url) ?: url)
        }
        return false
    }

    override fun shouldInterceptRequest(view: WebView, request: WebResourceRequest): WebResourceResponse? {
        if (request.method != "GET") return null
        if (!request.url.scheme.equals("http", true) && !request.url.scheme.equals("https", true)) return null
        val receipt = synchronized(lock) { if (closed) return empty(410, "Gone") else navigation }
        var url = request.url.toString().substringBefore('#')
        if (request.isForMainFrame && TrustedWebOrigin.musicDocumentIdentity(url) != receipt.url) return empty(410, "Gone")
        return try {
            val manager = CookieManager.getInstance()
            val headers = request.requestHeaders.filterKeys { key ->
                // The native client returns a complete body and has no WebView cache entry for a 304.
                !key.equals("cookie", true) && !key.equals("if-none-match", true) && !key.equals("if-modified-since", true)
            }.toMutableMap()
            for (hop in 0..8) {
                val outgoing = JSONObject(headers.toMap())
                manager.getCookie(url)?.let { outgoing.put("Cookie", it) }
                val arguments = JSONObject().put("url", url).put("headers", outgoing).put("ticket", ticket)
                val reply = nativeData(Native.action("web", "musicRequest", arguments.toString()))
                synchronized(lock) {
                    if (closed || navigation !== receipt) return empty(410, "Gone")
                    val cookies = reply.getJSONArray("cookies")
                    repeat(cookies.length()) { manager.setCookie(url, cookies.getString(it)) }
                }
                val status = reply.getInt("status")
                if (status in listOf(301, 302, 303, 307, 308)) {
                    val target = reply.getString("redirect")
                    if (hop + receipt.redirects >= 8) return empty(502, "Redirect loop")
                    if (request.isForMainFrame) {
                        view.post {
                            synchronized(lock) {
                                if (!closed && navigation === receipt) {
                                    navigation = Navigation(checkNotNull(TrustedWebOrigin.musicDocumentIdentity(target)), receipt.redirects + 1)
                                    view.loadUrl(target)
                                }
                            }
                        }
                        return empty(200, "OK")
                    }
                    val from = Uri.parse(url)
                    val destination = Uri.parse(target)
                    if (!from.scheme.equals(destination.scheme, true) || !from.host.equals(destination.host, true) ||
                        port(from) != port(destination)) {
                        headers.keys.removeAll { it.equals("authorization", true) }
                    }
                    url = target
                    continue
                }
                val contentType = reply.getString("contentType")
                val mime = contentType.substringBefore(';').trim().ifBlank { "application/octet-stream" }
                val charset = Regex("(?i)charset\\s*=\\s*\"?([^;\" ]+)").find(contentType)?.groupValues?.get(1)
                val responseHeaders = reply.getJSONObject("headers")
                val values = responseHeaders.keys().asSequence().filter { it != "set-cookie" && it != "transfer-encoding" }
                    .associateWith { responseHeaders.getString(it) }.toMutableMap()
                val decoded = Base64.decode(reply.getString("body"), Base64.DEFAULT)
                val inject = request.isForMainFrame && mime.equals("text/html", true)
                val script = MusicHttpBridge.script()
                val body = if (inject) MusicHtmlInjection.inject(decoded, script) else decoded
                if (inject) {
                    val csp = values.keys.firstOrNull { it.equals("content-security-policy", true) }
                    if (csp != null) values[csp] = MusicHtmlInjection.allowScriptHash(
                        values.getValue(csp), MusicHtmlInjection.scriptHash(script))
                }
                return WebResourceResponse(mime, charset, status, "HTTP $status", values, ByteArrayInputStream(body))
            }
            empty(502, "Redirect loop")
        } catch (error: NativeFailure) {
            Log.d("InfiniteTexture", "音乐页面请求失败", error)
            empty(502, "Request failed")
        }
    }

    fun close() {
        synchronized(lock) { closed = true }
        nativeData(Native.action("web", "closeMusic", JSONObject().put("ticket", ticket).toString()))
    }

    private fun port(url: Uri): Int = if (url.port != -1) url.port else if (url.scheme.equals("https", true)) 443 else 80

    private fun empty(status: Int, reason: String) = WebResourceResponse("text/plain", "UTF-8", status,
        reason, emptyMap(), ByteArrayInputStream(ByteArray(0)))
}
