package com.redcode.im.androidapp.feature.chat

import java.io.File
import java.util.concurrent.ConcurrentHashMap
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json

/**
 * 语音消息转文字结果的本地持久化缓存（按 `attachment.key` 索引），
 * 点击同一条语音消息气泡时直接秒开，无需重复推理。
 */
interface VoiceTranscriptCacheStore {
    fun get(key: String): String?

    suspend fun put(key: String, text: String)

    suspend fun clear()
}

class InMemoryVoiceTranscriptCacheStore : VoiceTranscriptCacheStore {
    private val map = ConcurrentHashMap<String, String>()

    override fun get(key: String): String? = map[key]

    override suspend fun put(key: String, text: String) {
        if (key.isNotBlank() && text.isNotBlank()) map[key] = text
    }

    override suspend fun clear() {
        map.clear()
    }
}

class FileVoiceTranscriptCacheStore(
    private val cacheFile: File,
    private val maxEntries: Int = 2000,
) : VoiceTranscriptCacheStore {
    private val json = Json { ignoreUnknownKeys = true }
    private val writeMutex = Mutex()
    private val cache = ConcurrentHashMap<String, String>()

    @Volatile
    private var loaded = false

    private fun ensureLoaded() {
        if (loaded) return
        synchronized(this) {
            if (loaded) return
            if (cacheFile.isFile) {
                runCatching {
                    val decoded = json.decodeFromString<Map<String, String>>(cacheFile.readText())
                    cache.putAll(decoded)
                }
            }
            loaded = true
        }
    }

    override fun get(key: String): String? {
        if (key.isBlank()) return null
        ensureLoaded()
        return cache[key]
    }

    override suspend fun put(key: String, text: String) {
        val normalizedKey = key.trim()
        val normalizedText = text.trim()
        if (normalizedKey.isEmpty() || normalizedText.isEmpty()) return
        ensureLoaded()
        cache[normalizedKey] = normalizedText
        persist()
    }

    override suspend fun clear() {
        writeMutex.withLock {
            cache.clear()
            loaded = true
            withContext(Dispatchers.IO) {
                cacheFile.delete()
            }
        }
    }

    private suspend fun persist() {
        writeMutex.withLock {
            withContext(Dispatchers.IO) {
                cacheFile.parentFile?.mkdirs()
                val snapshot =
                    if (cache.size <= maxEntries) {
                        cache.toMap()
                    } else {
                        cache.entries.toList().takeLast(maxEntries).associate { it.key to it.value }.also { trimmed ->
                            cache.clear()
                            cache.putAll(trimmed)
                        }
                    }
                val tmp = File(cacheFile.parentFile, "${cacheFile.name}.tmp")
                tmp.writeText(json.encodeToString(snapshot))
                if (cacheFile.exists()) cacheFile.delete()
                tmp.renameTo(cacheFile)
            }
        }
    }
}
