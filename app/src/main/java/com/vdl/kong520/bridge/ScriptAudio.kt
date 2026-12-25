package com.vdl.kong520.bridge

import android.media.AudioAttributes
import android.media.MediaDataSource
import android.media.MediaExtractor
import android.media.MediaFormat
import android.media.MediaPlayer
import android.os.Handler
import android.os.HandlerThread
import org.json.JSONArray
import org.json.JSONObject
import java.io.IOException
import java.util.concurrent.CompletableFuture
import java.util.concurrent.ExecutionException
import java.util.concurrent.TimeUnit
import java.util.concurrent.TimeoutException

internal class ScriptAudio {
    private class Source(private val data: ByteArray) : MediaDataSource() {
        override fun getSize() = data.size.toLong()
        override fun close() = Unit

        override fun readAt(position: Long, buffer: ByteArray, offset: Int, size: Int): Int {
            if (size == 0) return 0
            if (position < 0 || position >= data.size) return -1
            val start = position.toInt()
            val count = minOf(data.size - start, size)
            data.copyInto(buffer, offset, start, start + count)
            return count
        }
    }

    private class Channel(val player: MediaPlayer, var paused: Boolean) {
        var volume = 1.0
        var muted = false

        fun updateGain() {
            val gain = if (muted) 0f else volume.toFloat()
            player.setVolume(gain, gain)
        }
    }

    private val thread = HandlerThread("Infinitecz-ScriptAudio").apply { start() }
    private val audio = Handler(thread.looper)
    private val sounds = mutableMapOf<Int, ByteArray>()
    private val channels = mutableMapOf<Int, Channel>()
    private var soundId = 0
    private var channelId = 0
    private var closed = false

    // The native script worker issues one synchronous request at a time.
    fun call(command: String, bytes: ByteArray?): String {
        val args = JSONArray(command)
        val reply = CompletableFuture<Any>()
        if (closed) return failure("script audio is closed")
        audio.post {
            try {
                when (args.getString(0)) {
                    "scriptMediaCreate" -> {
                        check(sounds.size < SOUND_LIMIT) { "script audio sound limit reached" }
                        reply.complete(register(requireNotNull(bytes), args.getString(1)))
                    }
                    "scriptMediaPlay" -> {
                        val data = sounds[args.getInt(1)] ?: error("script audio sound is closed")
                        check(channels.size < CHANNEL_LIMIT) { "script audio channel limit reached" }
                        reply.complete(prepare(data, args.getInt(2) == 1))
                    }
                    else -> reply.complete(control(args))
                }
            } catch (error: IOException) {
                reply.completeExceptionally(error)
            } catch (error: IllegalStateException) {
                reply.completeExceptionally(error)
            } catch (error: IllegalArgumentException) {
                reply.completeExceptionally(error)
            }
        }
        return try {
            val value = reply.get(TIMEOUT_MS, TimeUnit.MILLISECONDS)
            JSONObject().put("value", value).toString()
        } catch (error: ExecutionException) {
            failure(error.cause!!.message.orEmpty())
        } catch (_: TimeoutException) {
            close()
            failure("script audio timed out")
        } catch (_: InterruptedException) {
            close()
            Thread.currentThread().interrupt()
            failure("script audio interrupted")
        }
    }

    private fun prepare(data: ByteArray, paused: Boolean): Int {
        val player = MediaPlayer()
        var attached = false
        try {
            player.setAudioAttributes(AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
            player.setDataSource(Source(data))
            player.prepare()
            val id = play(player, paused)
            attached = true
            return id
        } finally {
            if (!attached) player.release()
        }
    }

    private fun register(data: ByteArray, name: String): JSONObject {
        val extractor = MediaExtractor()
        val duration: Long
        try {
            extractor.setDataSource(Source(data))
            val tracks = List(extractor.trackCount, extractor::getTrackFormat)
            check(tracks.none { it.getString(MediaFormat.KEY_MIME)!!.startsWith("video/") }) { "video track in script audio" }
            val track = tracks.firstOrNull { it.getString(MediaFormat.KEY_MIME)!!.startsWith("audio/") }
                ?: error("missing audio track")
            check(track.containsKey(MediaFormat.KEY_DURATION)) { "unknown audio duration" }
            duration = TimeUnit.MICROSECONDS.toMillis(track.getLong(MediaFormat.KEY_DURATION))
        } finally {
            extractor.release()
        }
        soundId++
        sounds[soundId] = data
        return JSONObject().put("id", soundId).put("name", name).put("duration", duration)
    }

    private fun play(player: MediaPlayer, paused: Boolean): Int {
        channelId++
        val id = channelId
        player.setOnCompletionListener { stop(id) }
        player.setOnErrorListener { _, _, _ -> stop(id); true }
        if (!paused) player.start()
        channels[id] = Channel(player, paused)
        return id
    }

    private fun stop(id: Int) {
        channels.remove(id)?.player?.release()
    }

    private fun control(args: JSONArray): Any {
        val method = args.getString(0)
        val id = args.getInt(1)
        when (method) {
            "scriptMediaRelease" -> { sounds.remove(id); return JSONObject.NULL }
            "scriptMediaStop" -> { stop(id); return JSONObject.NULL }
            "scriptMediaIsPlaying" -> return id in channels
        }
        val channel = channels[id] ?: error("script audio channel is closed")
        val player = channel.player
        try {
            when (method) {
                "scriptMediaGetVolume" -> return channel.volume
                "scriptMediaGetMute" -> return channel.muted
                "scriptMediaGetPaused" -> return channel.paused
                "scriptMediaGetPosition" -> return player.currentPosition.also { check(it >= 0) }
                "scriptMediaSetVolume" -> {
                    channel.volume = args.getDouble(2)
                    channel.updateGain()
                }
                "scriptMediaSetMute" -> {
                    channel.muted = args.getInt(2) == 1
                    channel.updateGain()
                }
                "scriptMediaSetPosition" -> {
                    val position = args.getInt(2)
                    require(position in 0..player.duration) { "script audio position is outside the sound" }
                    player.seekTo(position.toLong(), MediaPlayer.SEEK_CLOSEST)
                }
                "scriptMediaSetPaused" -> {
                    val paused = args.getInt(2) == 1
                    if (paused != channel.paused) {
                        if (paused) player.pause() else player.start()
                        channel.paused = paused
                    }
                }
                else -> error("unknown audio operation")
            }
        } catch (error: IllegalStateException) {
            stop(id)
            throw error
        }
        return JSONObject.NULL
    }

    fun close() {
        if (closed) return
        closed = true
        audio.post {
            channels.values.forEach { it.player.release() }
            channels.clear()
            sounds.clear()
            thread.quitSafely()
        }
        thread.join(TIMEOUT_MS)
    }

    private fun failure(message: String) = JSONObject().put("error", message).toString()

    private companion object {
        const val SOUND_LIMIT = 16
        const val CHANNEL_LIMIT = 8
        const val TIMEOUT_MS = 2000L
    }
}
