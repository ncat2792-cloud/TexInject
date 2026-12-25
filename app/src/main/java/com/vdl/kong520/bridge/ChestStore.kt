package com.vdl.kong520.bridge

import android.content.ContentValues
import android.content.Context
import android.database.sqlite.SQLiteDatabase
import android.database.sqlite.SQLiteOpenHelper
import org.json.JSONArray
import org.json.JSONObject

internal class ChestStore(context: Context, name: String) : SQLiteOpenHelper(context, name, null, 1) {
    override fun onCreate(db: SQLiteDatabase) {
        db.execSQL("""CREATE TABLE containers (
            world_id TEXT NOT NULL, dimension INTEGER NOT NULL,
            x INTEGER NOT NULL, y INTEGER NOT NULL, z INTEGER NOT NULL,
            container_type INTEGER NOT NULL, slot_count INTEGER NOT NULL,
            items_json TEXT NOT NULL, observed_at INTEGER NOT NULL,
            PRIMARY KEY (world_id, dimension, x, y, z))""")
        db.execSQL("CREATE INDEX containers_world_seen ON containers(world_id, observed_at DESC)")
    }

    override fun onUpgrade(db: SQLiteDatabase, oldVersion: Int, newVersion: Int) =
        error("箱子记忆数据库版本不兼容  $oldVersion → $newVersion")

    fun save(rows: JSONArray) {
        val db = writableDatabase
        val worlds = mutableSetOf<String>()
        db.beginTransaction()
        try {
            for (index in 0 until rows.length()) {
                val row = rows.getJSONObject(index)
                val world = row.getString("worldId")
                worlds.add(world)
                val values = ContentValues().apply {
                    put("world_id", world)
                    for (key in listOf("dimension", "x", "y", "z")) put(key, row.getInt(key))
                    put("container_type", 0)
                    put("slot_count", row.getInt("slotCount"))
                    put("items_json", row.getJSONArray("items").toString())
                    put("observed_at", System.currentTimeMillis())
                }
                db.replaceOrThrow("containers", null, values)
            }
            for (world in worlds) db.execSQL("""DELETE FROM containers WHERE world_id=? AND rowid NOT IN
                (SELECT rowid FROM containers WHERE world_id=? ORDER BY observed_at DESC, rowid DESC LIMIT 4096)""",
                arrayOf(world, world))
            db.setTransactionSuccessful()
        } finally {
            db.endTransaction()
        }
    }

    fun search(input: JSONObject): JSONObject {
        val world = input.getString("worldId")
        val query = input.getString("query").trim().lowercase()
        val limit = input.getInt("limit")
        var offset = input.getInt("offset")
        val rows = JSONArray()
        val names = mutableMapOf<Pair<String, Int>, String>()
        val response = JSONObject().put("worldId", world).put("ready", true).put("entries", rows)
        val fields = arrayOf("dimension", "x", "y", "z", "slot_count", "observed_at", "items_json")
        val range = if (query.isEmpty()) "$offset, ${limit + 1}" else null
        readableDatabase.query("containers", fields, "world_id=?", arrayOf(world), null, null,
            "observed_at DESC, dimension, x, y, z", range).use { cursor ->
            while (cursor.moveToNext()) {
                val x = cursor.getInt(1)
                val y = cursor.getInt(2)
                val z = cursor.getInt(3)
                val items = JSONArray(cursor.getString(6))
                if (query !in "$x $y $z" && !contains(items, query, names)) continue
                if (query.isNotEmpty() && offset > 0) {
                    offset--
                    continue
                }
                if (rows.length() == limit) return response.put("hasMore", true)
                rows.put(JSONObject().put("dimension", cursor.getInt(0)).put("x", x).put("y", y).put("z", z)
                    .put("slotCount", cursor.getInt(4)).put("observedAt", cursor.getLong(5)).put("items", items))
            }
        }
        return response.put("hasMore", false)
    }

    private fun contains(items: JSONArray, query: String, names: MutableMap<Pair<String, Int>, String>): Boolean {
        for (i in 0 until items.length()) {
            val item = items.getJSONObject(i)
            val id = item.getString("id")
            if (query in id.lowercase()) return true
            val aux = item.getInt("aux")
            val label = names.getOrPut(id to aux) { itemName(id, aux).lowercase() }
            if (query in label) return true
        }
        return false
    }

    companion object {
        const val DATABASE = "infinitecz_chest_memory_v1.db"

        fun itemName(identifier: String, aux: Int): String {
            val args = JSONObject().put("identifier", identifier).put("aux", aux)
            return nativeData(Native.action("itemNames", "get", args.toString())).getString("name")
        }
    }
}
