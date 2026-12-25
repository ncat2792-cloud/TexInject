package com.vdl.kong520.resources

import java.io.File
import java.nio.file.Files
import java.nio.file.LinkOption.NOFOLLOW_LINKS
import java.util.regex.Pattern
import java.util.regex.PatternSyntaxException

internal class CleanupRules(csv: String, invalid: (PatternSyntaxException) -> Unit) {
    private val patterns = csv.split(',').mapNotNull { entry ->
        val text = entry.trim()
        if (text.isEmpty()) null else try { Pattern.compile(text) }
        catch (error: PatternSyntaxException) { invalid(error); null }
    }
    val empty get() = patterns.isEmpty()
    fun matches(name: String) = patterns.any { it.matcher(name).matches() }
}

/** The writable source and library live in dataDir, outside these two game cache roots. */
internal class CleanupTree(filesDirectory: File) {
    private val files = filesDirectory.canonicalFile.toPath()
    val roots = listOf("packcache", "resource_packs").map { files.resolve("games/com.netease/$it").toFile() }

    fun contains(root: File, file: File): Boolean {
        val boundary = root.toPath()
        val path = file.toPath()
        if (!boundary.startsWith(files) || !path.startsWith(boundary) || path.normalize() != path) return false
        var cursor = path
        while (cursor != files) {
            if (Files.isSymbolicLink(cursor)) return false
            cursor = cursor.parent
        }
        return true
    }

    fun clean(root: File, rules: CleanupRules, exactNames: Set<String>) {
        if (!contains(root, root)) return
        cleanDirectory(root, root, rules, exactNames)
    }

    private fun cleanDirectory(root: File, directory: File, rules: CleanupRules, exactNames: Set<String>) {
        val children = directory.listFiles() ?: return
        for (file in children) {
            if (!contains(root, file)) continue
            if (Files.isDirectory(file.toPath(), NOFOLLOW_LINKS)) {
                cleanDirectory(root, file, rules, exactNames)
                if (file.list()?.isEmpty() == true && contains(root, file)) file.delete()
            } else if (Files.isRegularFile(file.toPath(), NOFOLLOW_LINKS) &&
                (file.name in exactNames || rules.matches(file.name))) {
                if (contains(root, file)) file.delete()
            }
        }
    }
}
