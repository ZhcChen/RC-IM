package com.redcode.im.androidapp.feature.chat

import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonPrimitive

/** JNI 回调接口（由 proguard-rules.pro 保留类名与方法签名）。 */
interface TinyAsrProgressCallback {
    fun onProgress(progress: Float)
}

/**
 * TinyASR 原生库（`libtinyasr_jni.so`）JNI 桥接。
 * 所有模型缓存（tinylid + tinyasr LRU-1）在原生层加互斥锁管理，单进程线程安全。
 */
object TinyAsrNative {
    @Volatile
    private var loaded: Boolean = false

    private fun ensureLoaded() {
        if (!loaded) {
            synchronized(this) {
                if (!loaded) {
                    System.loadLibrary("tinyasr_jni")
                    loaded = true
                }
            }
        }
    }

    fun version(): Int {
        ensureLoaded()
        return nativeVersion()
    }

    fun detectLanguage(
        lidPath: String,
        vadPath: String?,
        pcm16k: FloatArray,
        candidatesCsv: String?,
    ): String? {
        ensureLoaded()
        return nativeDetectLanguage(lidPath, vadPath, pcm16k, candidatesCsv)
    }

    fun transcribeFile(
        asrPath: String,
        vadPath: String,
        paraPath: String?,
        lang: String,
        pcm16k: FloatArray,
        callback: TinyAsrProgressCallback?,
    ): String {
        ensureLoaded()
        return nativeTranscribeFile(asrPath, vadPath, paraPath, lang, pcm16k, callback)
    }

    fun releaseCache() {
        if (loaded) {
            runCatching { nativeReleaseCache() }
        }
    }

    @JvmStatic
    private external fun nativeVersion(): Int

    @JvmStatic
    private external fun nativeDetectLanguage(
        lidPath: String,
        vadPath: String?,
        pcm: FloatArray,
        candidates: String?,
    ): String?

    @JvmStatic
    private external fun nativeTranscribeFile(
        asrPath: String,
        vadPath: String,
        paraPath: String?,
        lang: String,
        pcm: FloatArray,
        callback: TinyAsrProgressCallback?,
    ): String

    @JvmStatic
    private external fun nativeReleaseCache()
}

/**
 * 将 `tinyasr_file_next` 输出的词段 JSON（外层可为二维数组或一维数组）拼接成自然文本：
 * - `join: true` 直接紧贴拼接（汉字、日文假名、标点、`\n`/`\n\n` 段落分隔符）；
 * - 否则在非开头且前一字符不是空白/换行时插入单个空格。
 */
object TinyAsrTranscriptAssembler {
    private val json = Json { ignoreUnknownKeys = true }

    fun assemble(rawJson: String): String {
        val trimmed = rawJson.trim()
        if (trimmed.isEmpty() || trimmed == "[]") return ""
        val root = runCatching { json.parseToJsonElement(trimmed) }.getOrNull() ?: return ""
        val sb = StringBuilder()
        appendElement(root, sb)
        return sb.toString().trim()
    }

    private fun appendElement(element: JsonElement, sb: StringBuilder) {
        when (element) {
            is JsonArray -> element.forEach { appendElement(it, sb) }
            is JsonObject -> {
                val text = element["text"]?.jsonPrimitive?.contentOrNull ?: return
                if (text.isEmpty()) return
                val join = element["join"]?.jsonPrimitive?.booleanOrNull == true
                if (!join && sb.isNotEmpty()) {
                    val last = sb[sb.length - 1]
                    if (last != ' ' && last != '\n' && last != '\r' && last != '\t') {
                        sb.append(' ')
                    }
                }
                sb.append(text)
            }
            else -> Unit
        }
    }

    /** 解析 `nativeDetectLanguage` 返回的 `"<code>:<prob>"` 格式。 */
    fun parseDetectedLanguage(raw: String?): Pair<String, Float>? {
        val value = raw?.trim().orEmpty()
        if (value.isEmpty()) return null
        val sep = value.lastIndexOf(':')
        if (sep <= 0 || sep == value.lastIndex) return null
        val code = value.substring(0, sep).trim()
        val prob = value.substring(sep + 1).toFloatOrNull() ?: return null
        if (code.isEmpty()) return null
        return code to prob
    }
}
