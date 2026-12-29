package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.data.settings.SettingsAPIEndpoint
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.ui.i18n.AppText
import java.io.BufferedInputStream
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.security.MessageDigest
import java.util.Locale
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.TimeUnit
import java.util.zip.GZIPInputStream
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json
import okhttp3.OkHttpClient
import okhttp3.Request

@Serializable
data class AsrModelFileSpec(
    val file: String,
    @SerialName("size")
    val sizeBytes: Long = 0L,
    val sha256: String = "",
)

@Serializable
data class AsrRuntimeManifest(
    val lid: AsrModelFileSpec,
    val vad: AsrModelFileSpec,
    val para: AsrModelFileSpec,
)

@Serializable
data class AsrLanguagePackSpec(
    val id: String,
    @SerialName("name")
    val label: String,
    val file: String,
    @SerialName("size")
    val sizeBytes: Long = 0L,
    val sha256: String = "",
    val languages: List<String> = emptyList(),
    val enabled: Boolean = true,
)

@Serializable
data class AsrModelsManifest(
    val enabled: Boolean = true,
    @SerialName("base_url")
    val baseUrl: String = "",
    @SerialName("runtime_files")
    val runtime: AsrRuntimeManifest,
    val packs: List<AsrLanguagePackSpec> = emptyList(),
    @SerialName("updated_at")
    val updatedAt: String? = null,
)

@Serializable
data class AsrDownloadUrlResponse(
    val file: String,
    val url: String,
    @SerialName("expires_in")
    val expiresInSeconds: Long = 3600L,
)

/**
 * 纯逻辑语言候选集构造与语言包匹配器（供单测与运行时共用）。
 */
object TinyAsrLanguageSelector {
    /**
     * 构造 `tinylid_detect` 候选列表：
     * - 仅包含已启用（或离线时已下载）语言包的语言代码；
     * - 界面为繁體中文时把 `zh-Hant` 排在 `zh-Hans` 前面，其余情况把 `zh-Hans` 排在前面，
     *   确保同音异体文字输出符合用户书写习惯。
     */
    fun buildCandidateList(
        packs: List<AsrLanguagePackSpec>,
        appLanguage: AppLanguage,
    ): String {
        val codes = linkedSetOf<String>()
        packs.forEach { pack ->
            pack.languages.forEach { raw ->
                val trimmed = raw.trim()
                if (trimmed.isNotEmpty()) codes.add(trimmed)
            }
        }
        val list = codes.toMutableList()
        if (list.contains("zh-Hans") && list.contains("zh-Hant")) {
            list.remove("zh-Hans")
            list.remove("zh-Hant")
            if (appLanguage == AppLanguage.TraditionalChinese) {
                list.add(0, "zh-Hant")
                list.add(1, "zh-Hans")
            } else {
                list.add(0, "zh-Hans")
                list.add(1, "zh-Hant")
            }
        }
        return list.joinToString(",")
    }

    /** 根据检测出的语言代码查找所属语言包与归一化后的 tinyasr 语言码。 */
    fun findPackForLanguage(
        packs: List<AsrLanguagePackSpec>,
        detectedCode: String,
        appLanguage: AppLanguage,
    ): Pair<AsrLanguagePackSpec, String>? {
        val normalized = detectedCode.trim()
        if (normalized.isEmpty()) return null

        // 1. 精确匹配（不区分大小写）
        for (pack in packs) {
            val match = pack.languages.firstOrNull { it.equals(normalized, ignoreCase = true) }
            if (match != null) return pack to match
        }

        // 2. 中文特殊归一化（zh -> zh-Hant / zh-Hans）
        val base = normalized.substringBefore('-').lowercase(Locale.ROOT)
        if (base == "zh") {
            val preferred = if (appLanguage == AppLanguage.TraditionalChinese) "zh-Hant" else "zh-Hans"
            for (pack in packs) {
                val match =
                    pack.languages.firstOrNull { it.equals(preferred, ignoreCase = true) }
                        ?: pack.languages.firstOrNull { it.startsWith("zh", ignoreCase = true) }
                if (match != null) return pack to match
            }
        }

        // 3. 基础语种前缀匹配（如 uz -> uz-Latn）
        for (pack in packs) {
            val match =
                pack.languages.firstOrNull {
                    it.substringBefore('-').equals(base, ignoreCase = true)
                }
            if (match != null) return pack to match
        }
        return null
    }

    /** `tinylid` 无法判定（极短语音/环境噪声）时按当前应用界面语言回落。 */
    fun fallbackPackAndLanguage(
        packs: List<AsrLanguagePackSpec>,
        appLanguage: AppLanguage,
    ): Pair<AsrLanguagePackSpec, String>? {
        val preferredCodes =
            when (appLanguage) {
                AppLanguage.SimplifiedChinese -> listOf("zh-Hans", "zh-Hant", "en")
                AppLanguage.TraditionalChinese -> listOf("zh-Hant", "zh-Hans", "en")
                AppLanguage.Spanish -> listOf("es", "en")
                AppLanguage.English -> listOf("en", "zh-Hans")
                AppLanguage.Japanese -> listOf("ja", "en")
                AppLanguage.German -> listOf("de", "en")
                AppLanguage.French -> listOf("fr", "en")
                AppLanguage.Russian -> listOf("ru", "en")
                AppLanguage.Hindi -> listOf("hi", "en")
                AppLanguage.FollowSystem -> listOf("en", "zh-Hans")
            }
        for (code in preferredCodes) {
            findPackForLanguage(packs, code, appLanguage)?.let { return it }
        }
        val first = packs.firstOrNull { it.languages.isNotEmpty() } ?: return null
        return first to first.languages.first()
    }
}

data class TinyAsrRuntimePaths(
    val lidPath: String,
    val vadPath: String,
    val paraPath: String,
)

/**
 * TinyASR 模型清单与磁盘缓存管理器：
 * - 清单来源：`GET /settings/asr-models`（缓存至 `asr-models/manifest.json`，断网可离线复用）；
 * - 下载校验：先按清单中 `.gz` 的 SHA-256 与字节数校验，通过后原子解压为未压缩 `.bin/.onnx/.tpar/.tzf`；
 * - 兼容清理：统计与清理同时纳入历史 `filesDir/models/`（旧 sherpa-onnx 缓存）。
 */
class TinyAsrModelManager(
    private val modelsDir: File,
    private val legacySherpaDir: File? = null,
    private val apiClient: APIClient? = null,
    private val httpClient: OkHttpClient = defaultHttpClient(),
    private val manifestTtlMs: Long = 5 * 60 * 1000L,
    private val clock: () -> Long = { System.currentTimeMillis() },
) {
    private val json = Json { ignoreUnknownKeys = true }
    private val manifestMutex = Mutex()
    private val fileLocks = ConcurrentHashMap<String, Mutex>()

    @Volatile
    private var cachedManifest: AsrModelsManifest? = null

    @Volatile
    private var manifestFetchedAtMs: Long = 0L

    private val manifestFile: File
        get() = File(modelsDir, "manifest.json")

    fun localFileFor(gzFileName: String): File {
        val safe = gzFileName.substringAfterLast('/')
        val uncompressed = if (safe.endsWith(".gz")) safe.removeSuffix(".gz") else safe
        return File(modelsDir, uncompressed)
    }

    private fun hashMarkerFor(localFile: File): File = File(localFile.parentFile, "${localFile.name}.sha256")

    fun isFileCached(spec: AsrModelFileSpec): Boolean {
        val local = localFileFor(spec.file)
        if (!local.isFile || local.length() <= 0L) return false
        if (spec.sha256.isBlank()) return true
        val marker = hashMarkerFor(local)
        if (!marker.isFile) return false
        return runCatching { marker.readText().trim().equals(spec.sha256, ignoreCase = true) }.getOrDefault(false)
    }

    fun isPackCached(pack: AsrLanguagePackSpec): Boolean =
        isFileCached(AsrModelFileSpec(pack.file, pack.sizeBytes, pack.sha256))

    fun isRuntimeReady(): Boolean {
        val manifest = loadCachedManifestSync() ?: return false
        return isFileCached(manifest.runtime.lid) &&
            isFileCached(manifest.runtime.vad) &&
            isFileCached(manifest.runtime.para)
    }

    fun loadCachedManifestSync(): AsrModelsManifest? {
        cachedManifest?.let { return it }
        if (!manifestFile.isFile) return null
        return runCatching {
            json.decodeFromString<AsrModelsManifest>(manifestFile.readText())
        }.getOrNull()?.also { cachedManifest = it }
    }

    suspend fun getManifest(forceRefresh: Boolean = false): AsrModelsManifest =
        manifestMutex.withLock {
            val now = clock()
            val current = cachedManifest ?: loadCachedManifestSync()
            if (!forceRefresh && current != null && manifestFetchedAtMs > 0L && now - manifestFetchedAtMs < manifestTtlMs) {
                return@withLock current
            }
            val remote =
                apiClient?.let { client ->
                    runCatching {
                        client.get<AsrModelsManifest>(SettingsAPIEndpoint.asrModels())
                    }.getOrNull()
                }
            if (remote != null) {
                cachedManifest = remote
                manifestFetchedAtMs = now
                withContext(Dispatchers.IO) {
                    modelsDir.mkdirs()
                    val tmp = File(modelsDir, "manifest.json.tmp")
                    tmp.writeText(json.encodeToString(remote))
                    if (manifestFile.exists()) manifestFile.delete()
                    tmp.renameTo(manifestFile)
                }
                return@withLock remote
            }
            current ?: throw VoiceTranscriptionException(AppText.string(R.string.g1_voice_manifest_unavailable))
        }

    suspend fun ensureRuntime(
        manifest: AsrModelsManifest,
        onProgress: (Float) -> Unit = {},
    ): TinyAsrRuntimePaths {
        val specs = listOf(manifest.runtime.lid, manifest.runtime.vad, manifest.runtime.para)
        val missing = specs.filterNot(::isFileCached)
        if (missing.isEmpty()) {
            onProgress(1f)
            return TinyAsrRuntimePaths(
                lidPath = localFileFor(manifest.runtime.lid.file).absolutePath,
                vadPath = localFileFor(manifest.runtime.vad.file).absolutePath,
                paraPath = localFileFor(manifest.runtime.para.file).absolutePath,
            )
        }
        val totalBytes = missing.sumOf { it.sizeBytes.coerceAtLeast(1L) }.toDouble()
        var doneBytes = 0.0
        for (spec in missing) {
            val weight = spec.sizeBytes.coerceAtLeast(1L).toDouble()
            ensureFile(manifest, spec) { p ->
                val overall = ((doneBytes + weight * p.coerceIn(0f, 1f)) / totalBytes).toFloat().coerceIn(0f, 1f)
                onProgress(overall)
            }
            doneBytes += weight
            onProgress((doneBytes / totalBytes).toFloat().coerceIn(0f, 1f))
        }
        return TinyAsrRuntimePaths(
            lidPath = localFileFor(manifest.runtime.lid.file).absolutePath,
            vadPath = localFileFor(manifest.runtime.vad.file).absolutePath,
            paraPath = localFileFor(manifest.runtime.para.file).absolutePath,
        )
    }

    suspend fun ensureLanguagePack(
        manifest: AsrModelsManifest,
        pack: AsrLanguagePackSpec,
        onProgress: (Float) -> Unit = {},
    ): File =
        ensureFile(
            manifest = manifest,
            spec = AsrModelFileSpec(pack.file, pack.sizeBytes, pack.sha256),
            onProgress = onProgress,
        )

    suspend fun ensureFile(
        manifest: AsrModelsManifest,
        spec: AsrModelFileSpec,
        onProgress: (Float) -> Unit = {},
    ): File {
        val lock = fileLocks.computeIfAbsent(spec.file) { Mutex() }
        return lock.withLock {
            val local = localFileFor(spec.file)
            if (isFileCached(spec)) {
                onProgress(1f)
                return@withLock local
            }
            withContext(Dispatchers.IO) {
                modelsDir.mkdirs()
                val downloadUrl = resolveDownloadUrl(manifest, spec.file)
                val gzPart = File(modelsDir, "${local.name}.gz.part")
                val outTmp = File(modelsDir, "${local.name}.tmp")
                gzPart.delete()
                outTmp.delete()
                try {
                    downloadAndVerifyGz(downloadUrl, spec, gzPart) { p ->
                        onProgress(p * 0.9f)
                    }
                    if (spec.file.endsWith(".gz", ignoreCase = true)) {
                        gunzipFile(gzPart, outTmp)
                    } else {
                        check(gzPart.renameTo(outTmp)) {
                            AppText.string(R.string.g1_model_file_write_failed, spec.file)
                        }
                    }
                    onProgress(0.98f)
                    if (local.exists()) local.delete()
                    check(outTmp.renameTo(local)) {
                        AppText.string(R.string.g1_model_file_write_failed, spec.file)
                    }
                    if (spec.sha256.isNotBlank()) {
                        hashMarkerFor(local).writeText(spec.sha256.lowercase(Locale.ROOT))
                    }
                    onProgress(1f)
                    local
                } finally {
                    gzPart.delete()
                    outTmp.delete()
                }
            }
        }
    }

    private suspend fun resolveDownloadUrl(manifest: AsrModelsManifest, fileName: String): String {
        val customBase = manifest.baseUrl.trim().trimEnd('/')
        if (customBase.isNotEmpty()) {
            return "$customBase/$fileName"
        }
        val client =
            apiClient
                ?: throw VoiceTranscriptionException(AppText.string(R.string.g1_voice_manifest_unavailable))
        return runCatching {
            client.get<AsrDownloadUrlResponse>(SettingsAPIEndpoint.asrModelDownloadUrl(fileName)).url
        }.getOrElse {
            val base = client.environment.apiBaseUrl.trimEnd('/')
            "$base/settings/asr-models/download/$fileName"
        }
    }

    private fun downloadAndVerifyGz(
        url: String,
        spec: AsrModelFileSpec,
        gzPart: File,
        onProgress: (Float) -> Unit,
    ) {
        val request = Request.Builder().url(url).build()
        httpClient.newCall(request).execute().use { response ->
            if (!response.isSuccessful) {
                throw VoiceTranscriptionException(
                    AppText.string(R.string.g1_model_download_failed, response.code, spec.file),
                )
            }
            val body = response.body
            val contentLength =
                body.contentLength().takeIf { it > 0L }
                    ?: spec.sizeBytes.takeIf { it > 0L }
                    ?: -1L
            val digest = MessageDigest.getInstance("SHA-256")
            var downloaded = 0L
            body.byteStream().use { input ->
                FileOutputStream(gzPart).use { output ->
                    val buf = ByteArray(64 * 1024)
                    while (true) {
                        val read = input.read(buf)
                        if (read < 0) break
                        output.write(buf, 0, read)
                        digest.update(buf, 0, read)
                        downloaded += read
                        if (contentLength > 0L) {
                            onProgress((downloaded.toFloat() / contentLength.toFloat()).coerceIn(0f, 1f))
                        }
                    }
                }
            }
            if (spec.sizeBytes > 0L && downloaded != spec.sizeBytes) {
                throw VoiceTranscriptionException(AppText.string(R.string.g1_model_file_incomplete, spec.file))
            }
            if (spec.sha256.isNotBlank()) {
                val actualSha = digest.digest().joinToString("") { "%02x".format(it.toInt() and 0xff) }
                if (!actualSha.equals(spec.sha256, ignoreCase = true)) {
                    throw VoiceTranscriptionException(AppText.string(R.string.g1_model_file_incomplete, spec.file))
                }
            }
        }
    }

    private fun gunzipFile(gzFile: File, targetFile: File) {
        GZIPInputStream(BufferedInputStream(FileInputStream(gzFile), 64 * 1024)).use { gis ->
            FileOutputStream(targetFile).use { fos ->
                val buf = ByteArray(64 * 1024)
                while (true) {
                    val read = gis.read(buf)
                    if (read < 0) break
                    fos.write(buf, 0, read)
                }
            }
        }
    }

    /** 统计 TinyASR 模型缓存及旧版 sherpa 缓存的总磁盘占用。 */
    suspend fun cacheSizeBytes(): Long =
        withContext(Dispatchers.IO) {
            dirSize(modelsDir) + (legacySherpaDir?.let(::dirSize) ?: 0L)
        }

    /** 释放内存模型句柄并清空全部本地 ASR 模型文件。 */
    suspend fun clearCache(): Long =
        withContext(Dispatchers.IO) {
            TinyAsrNative.releaseCache()
            cachedManifest = null
            manifestFetchedAtMs = 0L
            val before = dirSize(modelsDir) + (legacySherpaDir?.let(::dirSize) ?: 0L)
            modelsDir.deleteRecursively()
            legacySherpaDir?.deleteRecursively()
            before
        }

    private fun dirSize(dir: File): Long {
        if (!dir.exists()) return 0L
        return dir.walkTopDown().filter { it.isFile }.sumOf { it.length() }
    }

    companion object {
        private fun defaultHttpClient(): OkHttpClient =
            OkHttpClient.Builder()
                .connectTimeout(30, TimeUnit.SECONDS)
                .readTimeout(180, TimeUnit.SECONDS)
                .followRedirects(true)
                .build()
    }
}
