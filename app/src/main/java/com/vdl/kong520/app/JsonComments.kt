package com.vdl.kong520.app

/** kong.json permits line and block comments outside JSON strings. */
internal fun stripJsonComments(source: String): String = buildString(source.length) {
    var position = 0
    var quoted = false
    while (position < source.length) {
        val character = source[position]
        when {
            quoted -> {
                append(character)
                if (character == '\\' && position + 1 < source.length) {
                    append(source[++position])
                } else if (character == '"') {
                    quoted = false
                }
                position++
            }
            character == '"' -> {
                quoted = true
                append(character)
                position++
            }
            source.startsWith("//", position) -> {
                while (position < source.length && source[position] != '\n') position++
                append(' ')
            }
            source.startsWith("/*", position) -> {
                val end = source.indexOf("*/", position + 2)
                require(end >= 0) { "kong.json 的块注释未闭合" }
                append(' ')
                position = end + 2
            }
            else -> {
                append(character)
                position++
            }
        }
    }
}
