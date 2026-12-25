package com.vdl.kong520.web

import java.net.URI
import java.net.URISyntaxException
import java.util.Locale

internal class TrustedWebOrigin private constructor(private val host: String, private val port: Int) {
    fun permits(url: String): Boolean {
        val target = from(url) ?: return false
        return host == target.host && port == target.port
    }

    companion object {
        fun from(url: String): TrustedWebOrigin? {
            if (url.any { it <= ' ' || it == '\\' }) return null
            val uri = parse(url) ?: return null
            if (!uri.scheme.equals("https", true) || uri.rawUserInfo != null || uri.host.isNullOrEmpty()) return null
            val port = if (uri.port == -1) 443 else uri.port
            if (port !in 1..65535) return null
            return TrustedWebOrigin(uri.host.lowercase(Locale.ROOT), port)
        }

        fun documentIdentity(url: String): String? {
            val origin = from(url) ?: return null
            val uri = URI(url).normalize()
            return "https://${origin.host}:${origin.port}${uri.rawPath.ifEmpty { "/" }}" +
                (uri.rawQuery?.let { "?$it" } ?: "")
        }

        fun musicPermits(source: String, target: String): Boolean {
            val first = parse(source) ?: return false
            val second = parse(target) ?: return false
            val firstScheme = first.scheme?.lowercase(Locale.ROOT) ?: return false
            val secondScheme = second.scheme?.lowercase(Locale.ROOT) ?: return false
            if (firstScheme != secondScheme || firstScheme !in setOf("http", "https")) return false
            if (first.rawUserInfo != null || second.rawUserInfo != null) return false
            if (first.host.isNullOrEmpty() || second.host.isNullOrEmpty()) return false
            if (!first.host.equals(second.host, true)) return false
            val firstPort = if (first.port != -1) first.port else if (firstScheme == "https") 443 else 80
            val secondPort = if (second.port != -1) second.port else if (secondScheme == "https") 443 else 80
            return firstPort == secondPort
        }

        fun musicDocumentIdentity(url: String): String? {
            val uri = parse(url)?.normalize() ?: return null
            val scheme = uri.scheme?.lowercase(Locale.ROOT) ?: return null
            if (scheme != "http" && scheme != "https") return null
            if (uri.host.isNullOrEmpty() || uri.rawUserInfo != null) return null
            val port = if (uri.port != -1) uri.port else if (scheme == "https") 443 else 80
            if (port !in 1..65535) return null
            return "$scheme://${uri.host.lowercase(Locale.ROOT)}:$port${uri.rawPath.ifEmpty { "/" }}" +
                (uri.rawQuery?.let { "?$it" } ?: "")
        }

        fun resolveHttps(base: String, location: String): String? {
            if (from(base) == null || location.any { it <= ' ' || it == '\\' }) return null
            val reference = parse(location) ?: return null
            val parent = URI(base)
            val target = if (reference.scheme == null && reference.rawAuthority == null && reference.rawPath.isEmpty()) {
                base.substringBefore('#').substringBefore('?') +
                    ((reference.rawQuery ?: parent.rawQuery)?.let { "?$it" } ?: "") +
                    (reference.rawFragment?.let { "#$it" } ?: "")
            } else parent.resolve(reference).toString()
            return target.takeIf { from(it) != null }
        }

        private fun parse(value: String): URI? = try { URI(value) } catch (_: URISyntaxException) { null }
    }
}
