package com.vdl.kong520.ui

import android.content.res.AssetManager
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.util.LruCache
import com.vdl.kong520.app.stripJsonComments
import org.json.JSONArray
import org.json.JSONObject
import java.io.FileNotFoundException

/** The game APK exposes the vanilla pack through its activity's AssetManager, including splits. */
internal class ItemIcons(private val assets: AssetManager) {
    private val pack = if (assets.list("assets/resource_packs")?.contains("vanilla") == true)
        "assets/resource_packs/vanilla/" else "resource_packs/vanilla/"
    private val items = table("items.json", "items")
    private val blocks = table("blocks.json", "blocks")
    private val itemTextures = table("textures/item_texture.json", "texture_data")
    private val blockTextures = table("textures/terrain_texture.json", "texture_data")
    private data class Icon(val image: Bitmap?)
    private val cache = LruCache<Pair<String, Int>, Icon>(256)

    fun invalidate() {
        cache.evictAll()
    }

    fun get(id: String, aux: Int): Bitmap? {
        val key = id to aux
        val known = cache.get(key)
        if (known != null) return known.image
        val image = load(id.removePrefix("minecraft:"), aux)
        cache.put(key, Icon(image))
        return image
    }

    private fun table(file: String, section: String): JSONObject? {
        val input = open(file) ?: return null
        val text = input.bufferedReader(Charsets.UTF_8).use { it.readText() }
        val root = JSONObject(stripJsonComments(text))
        return root.optJSONObject(section) ?: root
    }

    private fun open(file: String) = try {
        assets.open(pack + file)
    } catch (_: FileNotFoundException) {
        null
    }

    private fun load(name: String, aux: Int): Bitmap? {
        val item = items?.opt(name) ?: items?.opt("minecraft:$name")
        val icon = texture(item, aux) ?: name
        val bitmap = decode(itemTextures, icon, "items", aux)
        if (bitmap != null || name == "shield") return bitmap
        val block = blocks?.opt(name) ?: blocks?.opt("minecraft:$name")
        return decode(blockTextures, texture(block, aux) ?: name, "blocks", aux)
    }

    private fun texture(value: Any?, aux: Int): String? = when (value) {
        is String -> value
        is JSONArray -> texture(value.opt(if (value.length() == 1) 0 else aux), aux)
        is JSONObject -> {
            val field = FIELDS.firstOrNull(value::has)
            field?.let { texture(value.get(it), aux) }
        }
        else -> null
    }

    private fun decode(atlas: JSONObject?, key: String, directory: String, aux: Int): Bitmap? {
        val path = texture(atlas?.opt(key), aux) ?: key
        val file = if (path.startsWith("textures/")) path else "textures/$directory/$path"
        val input = open(file.removeSuffix(".png") + ".png") ?: return null
        val bitmap = input.use { BitmapFactory.decodeStream(it) } ?: return null
        // Animated textures store square frames in a vertical strip.
        if (bitmap.height > bitmap.width && bitmap.height % bitmap.width == 0)
            return Bitmap.createBitmap(bitmap, 0, 0, bitmap.width, bitmap.width)
        return bitmap
    }

    private companion object {
        val FIELDS = listOf("icon", "carried_textures", "textures", "texture", "path", "front", "side", "up", "all")
    }
}
