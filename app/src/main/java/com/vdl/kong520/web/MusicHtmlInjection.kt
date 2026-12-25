package com.vdl.kong520.web

import java.security.MessageDigest
import java.util.Base64

/** Insert an ASCII bootstrap script into the first HTML head without decoding arbitrary document bytes. */
internal object MusicHtmlInjection {
    private val scriptStart = "<script>".toByteArray(Charsets.US_ASCII)
    private val scriptEnd = "</script>".toByteArray(Charsets.US_ASCII)

    fun scriptHash(script: String): String {
        val digest = MessageDigest.getInstance("SHA-256").digest(script.toByteArray(Charsets.UTF_8))
        return "'sha256-${Base64.getEncoder().encodeToString(digest)}'"
    }

    fun allowScriptHash(policy: String, hash: String): String = policy.split(',').joinToString(", ") { item ->
        val directives = item.trim().split(';').map(String::trim).filter(String::isNotEmpty).toMutableList()
        fun find(name: String) = directives.indexOfFirst {
            it.substringBefore(' ').substringBefore('\t').equals(name, ignoreCase = true)
        }
        val element = find("script-src-elem")
        val script = find("script-src")
        val target = if (element >= 0) element else if (script >= 0) script else find("default-src")
        if (target >= 0 && !directives[target].contains(hash)) directives[target] += " $hash"
        directives.joinToString("; ")
    }

    fun inject(document: ByteArray, script: String): ByteArray {
        val payload = script.toByteArray(Charsets.UTF_8)
        val tag = ByteArray(scriptStart.size + payload.size + scriptEnd.size)
        scriptStart.copyInto(tag, 0)
        payload.copyInto(tag, scriptStart.size)
        scriptEnd.copyInto(tag, scriptStart.size + payload.size)
        val at = insertionPoint(document)
        return ByteArray(document.size + tag.size).also { output ->
            document.copyInto(output, 0, 0, at)
            tag.copyInto(output, at)
            document.copyInto(output, at + tag.size, at, document.size)
        }
    }

    private fun insertionPoint(document: ByteArray): Int {
        var index = 0
        while (index + 5 <= document.size) {
            if (equalsIgnoreCase(document, index, "<head")) {
                val close = find(document, index + 5, '>'.code)
                if (close >= 0) return close + 1
            }
            ++index
        }
        return 0
    }

    private fun equalsIgnoreCase(document: ByteArray, start: Int, text: String): Boolean {
        if (start + text.length > document.size) return false
        for (offset in text.indices) {
            val actual = document[start + offset].toInt() and 0xff
            val expected = text[offset].code
            val lower = if (actual in 'A'.code..'Z'.code) actual + ('a' - 'A') else actual
            if (lower != expected) return false
        }
        return true
    }

    private fun find(document: ByteArray, start: Int, target: Int): Int {
        for (index in start until document.size) if ((document[index].toInt() and 0xff) == target) return index
        return -1
    }
}
