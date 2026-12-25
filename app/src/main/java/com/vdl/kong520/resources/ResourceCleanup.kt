package com.vdl.kong520.resources

import android.content.Context
import android.os.FileObserver
import android.util.Log
import com.vdl.kong520.bridge.NativeHost
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.nio.file.Files
import java.nio.file.LinkOption.NOFOLLOW_LINKS

/** Android owns Java regex compatibility and recursive filesystem observation. */
internal object ResourceCleanup {
    private val observers = mutableMapOf<String, FileObserver>()
    private var configuration = ""

    private fun rules(csv: String) = CleanupRules(csv) { Log.w("InfiniteTexture", "Invalid cleanup rule", it) }

    fun conflicts(state: JSONObject): Set<String> {
        val names = state.optJSONArray("conflictFileNames") ?: return emptySet()
        return (0 until names.length()).mapTo(HashSet()) { names.getString(it) }
    }

    fun afterDeployment(context: Context, state: JSONObject) {
        val names = conflicts(state)
        if (names.isNotEmpty()) clean(context, "", names)
    }

    @Synchronized
    fun clean(context: Context, csv: String, exactNames: Set<String> = emptySet()) {
        val rules = rules(csv)
        if (rules.empty && exactNames.isEmpty()) return
        val tree = try { CleanupTree(context.filesDir) }
        catch (error: IOException) {
            Log.w("InfiniteTexture", "Cleanup directory unavailable", error)
            return
        }
        tree.roots.forEachIndexed { index, root ->
            try { tree.clean(root, rules, if (index == 0) emptySet() else exactNames) }
            catch (error: IOException) { Log.w("InfiniteTexture", "Cleanup root unavailable", error) }
            catch (error: SecurityException) { Log.w("InfiniteTexture", "Cleanup root unavailable", error) }
        }
    }

    @Synchronized
    fun configure(context: Context) {
        val config = NativeHost.config
        val csv = if (config.fileWatchdog) config.cleanRules else ""
        val next = context.filesDir.absolutePath + "\n" + csv
        if (configuration == next) return
        stop()
        val rules = rules(csv)
        if (rules.empty) return
        val tree = try { CleanupTree(context.filesDir) }
        catch (error: IOException) {
            Log.w("InfiniteTexture", "Observer directory unavailable", error)
            return
        }
        configuration = next
        for (root in tree.roots) {
            try {
                if (!tree.contains(root, root)) continue
                if (!root.isDirectory && !root.mkdirs()) continue
                watch(tree, root, root, rules)
            } catch (error: IOException) { Log.w("InfiniteTexture", "Observer root unavailable", error) }
            catch (error: SecurityException) { Log.w("InfiniteTexture", "Observer root unavailable", error) }
        }
    }

    @Suppress("DEPRECATION")
    private fun watch(tree: CleanupTree, root: File, directory: File, rules: CleanupRules) {
        if (!tree.contains(root, directory) || !directory.isDirectory) return
        val path = directory.absolutePath
        if (path !in observers) {
            val observer = object : FileObserver(path, CREATE or MOVED_TO) {
                override fun onEvent(event: Int, name: String?) {
                    if (name == null || event and (CREATE or MOVED_TO) == 0) return
                    synchronized(ResourceCleanup) {
                        if (observers[path] !== this) return
                        val file = File(directory, name)
                        if (!tree.contains(root, file)) return
                        if (Files.isDirectory(file.toPath(), NOFOLLOW_LINKS)) watch(tree, root, file, rules)
                        else if (Files.isRegularFile(file.toPath(), NOFOLLOW_LINKS) && rules.matches(file.name)) file.delete()
                    }
                }
            }
            observers[path] = observer
            observer.startWatching()
        }
        directory.listFiles()?.forEach { child ->
            if (Files.isDirectory(child.toPath(), NOFOLLOW_LINKS)) watch(tree, root, child, rules)
        }
    }

    @Synchronized
    fun stop() {
        observers.values.forEach(FileObserver::stopWatching)
        observers.clear()
        configuration = ""
    }
}
