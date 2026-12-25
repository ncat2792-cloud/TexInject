package com.vdl.kong520.web

import com.vdl.kong520.bridge.NativeFailure

import android.util.Base64
import android.webkit.CookieManager
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.nativeData
import org.json.JSONObject
import java.io.ByteArrayInputStream
import java.util.UUID

internal class WebPolicy(seed: String, private val redirect: (Redirect) -> Unit) {
    class Redirect(val source: String, val target: String)
    private class Navigation(val identity: String, val redirects: Int) {
        val generation = UUID.randomUUID().toString()
    }

    val origin = requireNotNull(TrustedWebOrigin.from(seed)) { "WebUI requires HTTPS" }
    private val lock = Any()
    private val queryOwner = UUID.randomUUID().toString()
    private var navigation = Navigation(checkNotNull(TrustedWebOrigin.documentIdentity(seed)), 0)
    private var pending: Redirect? = null
    private var alive = true
    private var loaded = false

    fun permits(url: String) = origin.permits(url)

    fun beginNavigation(url: String): Boolean = synchronized(lock) {
        if (!alive || !permits(url)) return false
        closeQueries()
        navigation = Navigation(checkNotNull(TrustedWebOrigin.documentIdentity(url)), 0)
        pending = null
        loaded = false
        true
    }

    fun invalidate() = synchronized(lock) {
        closeQueries()
        alive = false
        pending = null
        loaded = false
    }

    fun isCurrent(url: String): Boolean = synchronized(lock) {
        alive && navigation.identity == TrustedWebOrigin.documentIdentity(url)
    }

    fun isLoaded(url: String): Boolean = synchronized(lock) {
        alive && loaded && pending == null && navigation.identity == TrustedWebOrigin.documentIdentity(url)
    }

    fun acceptRedirect(value: Redirect): String? = synchronized(lock) {
        if (!alive || pending !== value) return null
        closeQueries()
        navigation = Navigation(checkNotNull(TrustedWebOrigin.documentIdentity(value.target)), navigation.redirects + 1)
        pending = null
        loaded = false
        value.target
    }

    fun query(name: String, args: JSONObject): JSONObject? = synchronized(lock) {
        if (!alive || !loaded || pending != null) return null
        args.put("owner", queryOwner).put("document", navigation.generation)
        nativeData(Native.action("scriptQueries", name, args.toString()))
    }

    private fun closeQueries() {
        Native.action("scriptQueries", "close", JSONObject().put("owner", queryOwner).toString())
    }

    fun intercept(request: WebResourceRequest): WebResourceResponse? {
        val url = request.url.toString()
        if (!permits(url)) {
            return if (request.isForMainFrame || !request.url.scheme.equals("https", true)) denied() else null
        }
        if (!request.isForMainFrame) return null
        if (request.method != "GET") return denied()
        val receipt = synchronized(lock) {
            if (!alive || pending != null || navigation.identity != TrustedWebOrigin.documentIdentity(url)) return denied()
            closeQueries()
            loaded = false
            Navigation(navigation.identity, navigation.redirects).also { navigation = it }
        }
        return try { document(url, request.requestHeaders, receipt) }
        catch (_: NativeFailure) { denied() }
    }

    private fun document(url: String, headers: Map<String, String>, receipt: Navigation): WebResourceResponse {
        val cookies = CookieManager.getInstance()
        val requestHeaders = JSONObject()
        headers.forEach { (name, value) -> if (!name.equals("cookie", true)) requestHeaders.put(name, value) }
        cookies.getCookie(url)?.let { requestHeaders.put("Cookie", it) }
        val args = JSONObject().put("url", url).put("headers", requestHeaders)
        val reply = nativeData(Native.action("web", "document", args.toString()))
        synchronized(lock) {
            if (!alive || navigation !== receipt || pending != null) return denied()
            val receivedCookies = reply.getJSONArray("cookies")
            repeat(receivedCookies.length()) { cookies.setCookie(url, receivedCookies.getString(it)) }
        }
        val status = reply.getInt("status")
        if (status in listOf(301, 302, 303, 307, 308)) {
            val target = TrustedWebOrigin.resolveHttps(url, reply.getString("location"))?.takeIf(::permits)
                ?: return denied()
            val next = synchronized(lock) {
                if (!alive || navigation !== receipt || pending != null || receipt.redirects >= 6) return denied()
                Redirect(url, target).also { pending = it; loaded = false }
            }
            redirect(next)
            return response("text/html", "UTF-8", "", ByteArray(0))
        }
        if (status !in 200..299 || status == 204) return denied()
        val contentType = reply.getString("contentType")
        val mime = contentType.substringBefore(';').trim().ifBlank { "text/html" }
        val charset = Regex("(?i)charset\\s*=\\s*\"?([^;\" ]+)").find(contentType)?.groupValues?.get(1) ?: "UTF-8"
        val bytes = Base64.decode(reply.getString("body"), Base64.DEFAULT)
        synchronized(lock) {
            if (!alive || navigation !== receipt || pending != null) return denied()
            loaded = true
        }
        return response(mime, charset, reply.getString("csp"), bytes)
    }

    private fun response(mime: String, charset: String, originalCsp: String, bytes: ByteArray): WebResourceResponse {
        val csp = "frame-src 'none'; child-src 'none'; object-src 'none'; base-uri 'self'"
        val headers = mapOf("Cache-Control" to "no-store", "X-Content-Type-Options" to "nosniff",
            "Content-Security-Policy" to if (originalCsp.isBlank()) csp else "$originalCsp, $csp")
        return WebResourceResponse(mime, charset, 200, "OK", headers, ByteArrayInputStream(bytes))
    }

    private fun denied() = WebResourceResponse("text/plain", "UTF-8", 403, "Blocked",
        mapOf("Cache-Control" to "no-store"), ByteArrayInputStream(ByteArray(0)))
}
