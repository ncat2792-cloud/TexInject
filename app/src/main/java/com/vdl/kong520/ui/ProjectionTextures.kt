package com.vdl.kong520.ui

import android.app.Activity
import android.content.res.AssetManager
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.util.Log
import com.vdl.kong520.app.stripJsonComments
import com.vdl.kong520.bridge.Native
import com.vdl.kong520.bridge.NativeFailure
import com.vdl.kong520.bridge.nativeData
import com.vdl.kong520.feature.FeatureRegistry
import org.json.JSONArray
import org.json.JSONException
import org.json.JSONObject
import java.io.FileNotFoundException
import java.io.IOException
import java.nio.ByteBuffer
import java.util.Locale

/** Loads 6-face block textures from active resource packs + host APK vanilla assets and uploads them for projection. */
internal object ProjectionTextures {
    private const val MIN_TILE_SIZE = 16
    private const val MAX_TILE_SIZE = 64
    private const val MAX_LAYERS = 2048
    private const val TAG = "ProjectionTextures"

    private class PackCatalog(
        val iconRevision: String,
        val hasActivePacks: Boolean,
        val packs: List<String>,
        val blocks: JSONObject,
        val terrain: JSONObject,
        val subPathIndex: Map<String, String>
    )

    private class DecodedSquare(
        val size: Int,
        val argb: IntArray
    )

    private val lock = Any()
    private var catalog: PackCatalog? = null
    private val decodedRawCache = HashMap<String, DecodedSquare?>()
    private val tileExistsCache = HashMap<String, Boolean>()

    fun sync(activity: Activity) {
        val info = try {
            FeatureRegistry.query("building", "projectionMaterials")
        } catch (_: NativeFailure) {
            return
        }
        if (!info.optBoolean("ready", false) || info.optBoolean("texturesReady", false)) return
        val documentRevision = info.optString("documentRevision", "")
        if (documentRevision.isEmpty()) return
        val iconRevision = info.optString("iconRevision", "0")
        val hasActivePacks = info.optBoolean("hasActivePacks", false)
        val materials = info.optJSONArray("materials") ?: return
        if (materials.length() == 0) return

        val assets = activity.assets
        val pack = synchronized(lock) { ensureCatalog(assets, iconRevision, hasActivePacks) }
        val existsFn: (String) -> Boolean = { basePath -> tileExists(assets, pack, basePath) }

        val uniqueEntries = ArrayList<Pair<DecodedSquare, Int>>()
        val layerIndexByKey = HashMap<String, Int>()
        val faceLayers = JSONArray()
        var maxSourceSize = MIN_TILE_SIZE

        for (i in 0 until materials.length()) {
            val mat = materials.getJSONObject(i)
            val rawName = mat.optString("name", "")
            val aux = mat.optInt("aux", 0)
            val states = mat.optString("states", "")
            val facePaths = ProjectionTextureRules.resolveSixFacePaths(
                pack.blocks, pack.terrain, rawName, aux, states, existsFn
            )
            for (face in 0 until 6) {
                val rawPath = facePaths[face]
                val path = if (rawPath != null) resolveIndexedPath(pack, rawPath) else null
                val tint = ProjectionTextureRules.tintForBlock(rawName, path)
                val cacheKey = if (path == null) "" else "$path#$tint"
                val layer = resolveEntry(assets, pack, path, tint, cacheKey, layerIndexByKey, uniqueEntries)
                if (layer > 0) {
                    val sz = uniqueEntries[layer - 1].first.size
                    if (sz > maxSourceSize) maxSourceSize = sz
                }
                faceLayers.put(layer)
            }
        }
        if (uniqueEntries.isEmpty()) return

        val tileSize = when {
            maxSourceSize >= 64 -> MAX_TILE_SIZE
            maxSourceSize >= 32 -> 32
            else -> MIN_TILE_SIZE
        }
        val layerCount = uniqueEntries.size + 1
        val tileBytes = tileSize * tileSize * 4
        val buffer = ByteBuffer.allocateDirect(layerCount * tileBytes)
        buffer.put(solidWhiteTile(tileSize))
        for ((square, tint) in uniqueEntries) {
            buffer.put(scaleAndTint(square, tileSize, tint))
        }
        buffer.flip()

        val args = JSONObject()
            .put("documentRevision", documentRevision)
            .put("tileSize", tileSize)
            .put("layerCount", layerCount)
            .put("faceLayers", faceLayers)
        try {
            nativeData(Native.actionBinary("building", "uploadProjectionTextures",
                args.toString(), buffer, arrayOfNulls<ByteBuffer>(1)))
            Log.i(TAG, "Uploaded ${uniqueEntries.size} block textures (${tileSize}px) for ${materials.length()} materials")
        } catch (_: NativeFailure) {
            // Stale documentRevision after rapid reload is safely superseded by the newer load's sync.
        }
    }

    private fun resolveIndexedPath(pack: PackCatalog, basePath: String): String {
        val clean = basePath.removeSuffix(".png").removeSuffix(".tga")
        if (clean.startsWith("textures/blocks/") && clean.indexOf('/', "textures/blocks/".length) < 0) {
            val leaf = clean.substringAfterLast('/').lowercase(Locale.ROOT)
            val nested = pack.subPathIndex[leaf]
            if (nested != null && !assetExistsDirect(clean)) return nested
        }
        return clean
    }

    private fun assetExistsDirect(clean: String): Boolean {
        synchronized(lock) {
            tileExistsCache[clean]?.let { return it }
        }
        return false
    }

    private fun tileExists(assets: AssetManager, pack: PackCatalog, basePath: String): Boolean {
        val clean = basePath.removeSuffix(".png").removeSuffix(".tga")
        synchronized(lock) {
            tileExistsCache[clean]?.let { return it }
        }
        val candidates = if (clean.endsWith("grass_side")) {
            arrayOf("${clean}_carried.png", "$clean.png", "$clean.tga")
        } else {
            arrayOf("$clean.png", "$clean.tga")
        }
        var found = false
        if (pack.hasActivePacks && checkActivePackCandidates(candidates)) {
            found = true
        }
        if (!found) {
            outer@ for (rel in candidates) {
                for (packRoot in pack.packs) {
                    try {
                        assets.open(packRoot + rel).close()
                        found = true
                        break@outer
                    } catch (_: IOException) {
                        continue
                    }
                }
            }
        }
        if (!found && clean.startsWith("textures/blocks/")) {
            val leaf = clean.substringAfterLast('/').lowercase(Locale.ROOT)
            if (pack.subPathIndex.containsKey(leaf)) found = true
        }
        synchronized(lock) { tileExistsCache[clean] = found }
        return found
    }

    private fun resolveEntry(
        assets: AssetManager,
        pack: PackCatalog,
        path: String?,
        tint: Int,
        cacheKey: String,
        layerIndexByKey: HashMap<String, Int>,
        uniqueEntries: ArrayList<Pair<DecodedSquare, Int>>
    ): Int {
        if (path.isNullOrEmpty()) return 0
        layerIndexByKey[cacheKey]?.let { return it }
        if (uniqueEntries.size + 1 >= MAX_LAYERS) return 0
        val square = synchronized(lock) {
            if (decodedRawCache.containsKey(path)) {
                decodedRawCache[path]
            } else {
                val loaded = loadRawSquare(assets, pack, path)
                decodedRawCache[path] = loaded
                loaded
            }
        } ?: return 0
        val index = uniqueEntries.size + 1
        uniqueEntries.add(square to tint)
        layerIndexByKey[cacheKey] = index
        return index
    }

    private fun ensureCatalog(assets: AssetManager, iconRevision: String, hasActivePacks: Boolean): PackCatalog {
        val existing = catalog
        if (existing != null && existing.iconRevision == iconRevision && existing.hasActivePacks == hasActivePacks) {
            return existing
        }
        decodedRawCache.clear()
        tileExistsCache.clear()

        val root = if (assets.list("assets/resource_packs")?.contains("vanilla") == true) {
            "assets/resource_packs/"
        } else {
            "resource_packs/"
        }
        val names = assets.list(root.removeSuffix("/"))?.toList().orEmpty()
        val vanillaPacks = names
            .filter { it == "vanilla" || it.startsWith("vanilla_") }
            .sortedWith(::compareVanillaPack)
            .map { "$root$it/" }
        val ordered = if (vanillaPacks.isEmpty()) listOf("${root}vanilla/") else vanillaPacks
        val mergedBlocks = JSONObject()
        val mergedTerrain = JSONObject()
        val subPathIndex = HashMap<String, String>()
        for (packPath in ordered) {
            mergeAssetJsonTable(assets, "${packPath}blocks.json", "blocks", mergedBlocks)
            mergeAssetJsonTable(assets, "${packPath}textures/terrain_texture.json", "texture_data", mergedTerrain)
            indexBlockSubfolders(assets, packPath, "textures/blocks", 0, subPathIndex)
        }
        if (hasActivePacks) {
            readActivePackBytes(arrayOf("blocks.json"))?.second?.let { bytes ->
                mergeJsonText(bytes.toString(Charsets.UTF_8), "blocks", mergedBlocks)
            }
            readActivePackBytes(arrayOf("textures/terrain_texture.json"))?.second?.let { bytes ->
                mergeJsonText(bytes.toString(Charsets.UTF_8), "texture_data", mergedTerrain)
            }
        }
        return PackCatalog(iconRevision, hasActivePacks, ordered.reversed(), mergedBlocks, mergedTerrain, subPathIndex)
            .also { catalog = it }
    }

    private fun indexBlockSubfolders(
        assets: AssetManager,
        packPath: String,
        relDir: String,
        depth: Int,
        out: HashMap<String, String>
    ) {
        if (depth > 3) return
        val children = try {
            assets.list(packPath + relDir)
        } catch (_: IOException) {
            null
        } ?: return
        for (child in children) {
            val childRel = "$relDir/$child"
            if (child.endsWith(".png", ignoreCase = true) || child.endsWith(".tga", ignoreCase = true)) {
                if (depth > 0) {
                    val base = child.substringBeforeLast('.').lowercase(Locale.ROOT)
                    out[base] = childRel.substringBeforeLast('.')
                }
            } else if (!child.contains('.')) {
                indexBlockSubfolders(assets, packPath, childRel, depth + 1, out)
            }
        }
    }

    private fun mergeAssetJsonTable(assets: AssetManager, filePath: String, section: String, target: JSONObject) {
        val text = try {
            assets.open(filePath).bufferedReader(Charsets.UTF_8).use { it.readText() }
        } catch (_: FileNotFoundException) {
            return
        } catch (_: IOException) {
            return
        }
        mergeJsonText(text, section, target)
    }

    private fun mergeJsonText(text: String, section: String, target: JSONObject) {
        val parsed = try {
            JSONObject(stripJsonComments(text))
        } catch (_: JSONException) {
            return
        }
        val table = parsed.optJSONObject(section) ?: parsed
        val keys = table.keys()
        while (keys.hasNext()) {
            val key = keys.next()
            if (key == "format_version") continue
            target.put(key, table.get(key))
        }
    }

    private val emptyInputBuffer: ByteBuffer = ByteBuffer.allocateDirect(0)

    private fun checkActivePackCandidates(candidates: Array<String>): Boolean {
        val args = JSONObject()
            .put("checkOnly", true)
            .put("paths", JSONArray(candidates.toList()))
        return try {
            val res = nativeData(Native.actionBinary("building", "readProjectionPackAsset",
                args.toString(), emptyInputBuffer, arrayOfNulls<ByteBuffer>(1)))
            res.optBoolean("found", false)
        } catch (_: NativeFailure) {
            false
        }
    }

    private fun readActivePackBytes(candidates: Array<String>): Pair<String, ByteArray>? {
        val args = JSONObject().put("paths", JSONArray(candidates.toList()))
        val out = arrayOfNulls<ByteBuffer>(1)
        val res = try {
            nativeData(Native.actionBinary("building", "readProjectionPackAsset",
                args.toString(), emptyInputBuffer, out))
        } catch (_: NativeFailure) {
            return null
        }
        if (!res.optBoolean("found", false)) return null
        val buf = out[0] ?: return null
        val bytes = ByteArray(buf.remaining())
        buf.get(bytes)
        return res.optString("matchedPath", candidates[0]) to bytes
    }

    private fun loadRawSquare(assets: AssetManager, pack: PackCatalog, basePath: String): DecodedSquare? {
        val clean = basePath.removeSuffix(".png").removeSuffix(".tga")
        val candidates = if (clean.endsWith("grass_side")) {
            arrayOf("${clean}_carried.png", "$clean.png", "$clean.tga")
        } else {
            arrayOf("$clean.png", "$clean.tga")
        }
        var bitmap: Bitmap? = null
        if (pack.hasActivePacks) {
            readActivePackBytes(candidates)?.let { (matched, bytes) ->
                bitmap = if (matched.endsWith(".tga", ignoreCase = true)) {
                    parseTga(bytes)
                } else {
                    BitmapFactory.decodeByteArray(bytes, 0, bytes.size)
                }
            }
        }
        if (bitmap == null) {
            bitmap = (if (clean.endsWith("grass_side")) decodeAssetBitmap(assets, pack.packs, "${clean}_carried.png") else null)
                ?: decodeAssetBitmap(assets, pack.packs, "$clean.png")
                ?: decodeAssetTga(assets, pack.packs, "$clean.tga")
        }
        val decoded = bitmap ?: return null
        val square = if (decoded.height > decoded.width && decoded.width > 0 && decoded.height % decoded.width == 0) {
            Bitmap.createBitmap(decoded, 0, 0, decoded.width, decoded.width).also { decoded.recycle() }
        } else {
            decoded
        }
        val side = square.width.coerceIn(MIN_TILE_SIZE, MAX_TILE_SIZE)
        val norm = if (square.width == side && square.height == side) {
            square
        } else {
            Bitmap.createScaledBitmap(square, side, side, false).also { square.recycle() }
        }
        val pixels = IntArray(side * side)
        norm.getPixels(pixels, 0, side, 0, 0, side, side)
        norm.recycle()
        return DecodedSquare(side, pixels)
    }

    private fun scaleAndTint(square: DecodedSquare, targetSize: Int, tint: Int): ByteArray {
        val pixels = if (square.size == targetSize) {
            square.argb
        } else {
            val src = Bitmap.createBitmap(square.argb, square.size, square.size, Bitmap.Config.ARGB_8888)
            val scaled = Bitmap.createScaledBitmap(src, targetSize, targetSize, false)
            src.recycle()
            IntArray(targetSize * targetSize).also {
                scaled.getPixels(it, 0, targetSize, 0, 0, targetSize, targetSize)
                scaled.recycle()
            }
        }
        val applyTint = tint != 0 && isMostlyGrayscale(pixels)
        val tr = (tint shr 16) and 0xFF
        val tg = (tint shr 8) and 0xFF
        val tb = tint and 0xFF
        val out = ByteArray(pixels.size * 4)
        for (i in pixels.indices) {
            val argb = pixels[i]
            val a = (argb ushr 24) and 0xFF
            var r = (argb ushr 16) and 0xFF
            var g = (argb ushr 8) and 0xFF
            var b = argb and 0xFF
            if (applyTint) {
                r = (r * tr) / 255
                g = (g * tg) / 255
                b = (b * tb) / 255
            }
            val off = i * 4
            out[off] = r.toByte()
            out[off + 1] = g.toByte()
            out[off + 2] = b.toByte()
            out[off + 3] = a.toByte()
        }
        return out
    }

    private fun isMostlyGrayscale(pixels: IntArray): Boolean {
        var opaque = 0
        var gray = 0
        for (argb in pixels) {
            if (((argb ushr 24) and 0xFF) < 32) continue
            opaque++
            val r = (argb ushr 16) and 0xFF
            val g = (argb ushr 8) and 0xFF
            val b = argb and 0xFF
            if (kotlin.math.abs(r - g) <= 8 && kotlin.math.abs(g - b) <= 8) gray++
        }
        return opaque > 0 && gray * 10 >= opaque * 8
    }

    private fun decodeAssetBitmap(assets: AssetManager, packs: List<String>, relativePath: String): Bitmap? {
        for (pack in packs) {
            val stream = try {
                assets.open(pack + relativePath)
            } catch (_: FileNotFoundException) {
                continue
            } catch (_: IOException) {
                continue
            }
            val decoded = stream.use { BitmapFactory.decodeStream(it) }
            if (decoded != null) return decoded
        }
        return null
    }

    private fun decodeAssetTga(assets: AssetManager, packs: List<String>, relativePath: String): Bitmap? {
        for (pack in packs) {
            val bytes = try {
                assets.open(pack + relativePath).use { it.readBytes() }
            } catch (_: FileNotFoundException) {
                continue
            } catch (_: IOException) {
                continue
            }
            val decoded = parseTga(bytes)
            if (decoded != null) return decoded
        }
        return null
    }

    private fun parseTga(data: ByteArray): Bitmap? {
        if (data.size < 18) return null
        val idLen = data[0].toInt() and 0xFF
        val colorMapType = data[1].toInt() and 0xFF
        val imageType = data[2].toInt() and 0xFF
        if (colorMapType != 0 || (imageType != 2 && imageType != 10)) return null
        val width = (data[12].toInt() and 0xFF) or ((data[13].toInt() and 0xFF) shl 8)
        val height = (data[14].toInt() and 0xFF) or ((data[15].toInt() and 0xFF) shl 8)
        val bpp = data[16].toInt() and 0xFF
        val desc = data[17].toInt() and 0xFF
        if (width <= 0 || height <= 0 || width > 512 || height > 2048 || (bpp != 24 && bpp != 32)) return null
        val bytesPerPixel = bpp / 8
        val topOrigin = (desc and 0x20) != 0
        val total = width * height
        val raw = IntArray(total)
        var pos = 18 + idLen
        var dst = 0
        if (imageType == 2) {
            if (pos + total * bytesPerPixel > data.size) return null
            while (dst < total) {
                raw[dst++] = readTgaPixel(data, pos, bytesPerPixel)
                pos += bytesPerPixel
            }
        } else if (!decodeTgaRle(data, pos, bytesPerPixel, raw)) {
            return null
        }
        val pixels = if (topOrigin) raw else IntArray(total).also { flipped ->
            for (y in 0 until height) {
                System.arraycopy(raw, (height - 1 - y) * width, flipped, y * width, width)
            }
        }
        return Bitmap.createBitmap(pixels, width, height, Bitmap.Config.ARGB_8888)
    }

    private fun decodeTgaRle(data: ByteArray, start: Int, bytesPerPixel: Int, out: IntArray): Boolean {
        var pos = start
        var dst = 0
        while (dst < out.size && pos < data.size) {
            val header = data[pos++].toInt() and 0xFF
            val count = (header and 0x7F) + 1
            val end = minOf(out.size, dst + count)
            if ((header and 0x80) != 0) {
                if (pos + bytesPerPixel > data.size) return false
                val px = readTgaPixel(data, pos, bytesPerPixel)
                pos += bytesPerPixel
                while (dst < end) out[dst++] = px
            } else {
                if (pos + (end - dst) * bytesPerPixel > data.size) return false
                while (dst < end) {
                    out[dst++] = readTgaPixel(data, pos, bytesPerPixel)
                    pos += bytesPerPixel
                }
            }
        }
        return dst == out.size
    }

    private fun compareVanillaPack(a: String, b: String): Int {
        if (a == b) return 0
        if (a == "vanilla") return -1
        if (b == "vanilla") return 1
        val pa = a.removePrefix("vanilla_").split('.', '_')
        val pb = b.removePrefix("vanilla_").split('.', '_')
        val limit = maxOf(pa.size, pb.size)
        for (i in 0 until limit) {
            val sa = pa.getOrNull(i) ?: "0"
            val sb = pb.getOrNull(i) ?: "0"
            val na = sa.toIntOrNull()
            val nb = sb.toIntOrNull()
            val cmp = if (na != null && nb != null) na.compareTo(nb) else sa.compareTo(sb)
            if (cmp != 0) return cmp
        }
        return a.compareTo(b)
    }

    private fun readTgaPixel(data: ByteArray, pos: Int, bytesPerPixel: Int): Int {
        val b = data[pos].toInt() and 0xFF
        val g = data[pos + 1].toInt() and 0xFF
        val r = data[pos + 2].toInt() and 0xFF
        val a = if (bytesPerPixel == 4) data[pos + 3].toInt() and 0xFF else 0xFF
        return (a shl 24) or (r shl 16) or (g shl 8) or b
    }

    private fun solidWhiteTile(tileSize: Int): ByteArray = ByteArray(tileSize * tileSize * 4) { 0xFF.toByte() }
}
