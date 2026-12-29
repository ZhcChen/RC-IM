package com.redcode.im.androidapp.data.media

import java.io.File
import java.security.MessageDigest
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

data class CachedFileResource(
    val key: String,
    val localPath: String,
    val size: Long,
)

/** 019 FR-031：存储占用分类（按缓存文件扩展名，缓存文件名保留对象 key 的扩展名）。 */
enum class StorageCategory {
    Image,
    Video,
    File,
    Voice,
    AsrModel,
    Other,
    ;

    companion object {
        private val images = setOf("jpg", "jpeg", "png", "webp", "gif", "heic", "heif", "bmp", "avif")
        private val videos = setOf("mp4", "mov", "webm", "mkv", "3gp", "m4v", "avi")
        private val voices = setOf("m4a", "aac", "amr", "opus", "ogg", "oga", "3ga", "wav", "mp3", "flac")

        /** 未知扩展名（`.bin`）与临时文件归“其他”；常见文档、压缩包归“文件”。 */
        private val files =
            setOf("pdf", "doc", "docx", "xls", "xlsx", "ppt", "pptx", "txt", "csv", "rtf", "zip", "rar", "7z", "gz", "tar", "apk", "json", "xml", "md", "key", "pages", "numbers")

        fun forExtension(extension: String): StorageCategory =
            when (extension.lowercase()) {
                in images -> Image
                in videos -> Video
                in voices -> Voice
                in files -> File
                else -> Other
            }

        fun forFileName(name: String): StorageCategory = forExtension(name.substringAfterLast('.', missingDelimiterValue = ""))
    }
}

class FileResourceCache(
    private val rootDirectory: File,
    private val maxTotalBytes: Long? = 500L * 1024L * 1024L,
) {
    suspend fun get(key: String, expectedSize: Long? = null): CachedFileResource? =
        withContext(Dispatchers.IO) {
            val normalizedKey = key.trim().takeIf { it.isNotBlank() } ?: return@withContext null
            val file = fileFor(normalizedKey)
            if (!file.isFile || !file.isValid(expectedSize)) {
                file.delete()
                return@withContext null
            }
            val now = System.currentTimeMillis()
            if (now - file.lastModified() > ACCESS_TOUCH_INTERVAL_MS) {
                runCatching { file.setLastModified(now) }
            }
            CachedFileResource(key = normalizedKey, localPath = file.absolutePath, size = file.length())
        }

    suspend fun put(key: String, bytes: ByteArray, expectedSize: Long? = bytes.size.toLong()): CachedFileResource =
        withContext(Dispatchers.IO) {
            val normalizedKey = key.trim()
            require(normalizedKey.isNotBlank()) { "cache key 不能为空" }
            if (expectedSize != null) {
                require(bytes.size.toLong() == expectedSize) { "缓存文件大小不匹配" }
            }
            rootDirectory.mkdirs()
            val target = fileFor(normalizedKey)
            val temp = File(target.parentFile, "${target.name}.tmp")
            temp.writeBytes(bytes)
            if (target.exists()) target.delete()
            check(temp.renameTo(target)) { "写入缓存文件失败" }
            evictIfNeeded()
            CachedFileResource(key = normalizedKey, localPath = target.absolutePath, size = target.length())
        }

    /** 在缓存根目录创建同分区 `.tmp` 临时文件，便于流式下载后零拷贝硬链接落位。 */
    fun allocateTempFile(prefix: String = "dl-"): File {
        rootDirectory.mkdirs()
        return File.createTempFile(prefix, ".tmp", rootDirectory)
    }

    /**
     * 把已落盘的源文件放入缓存而不读入内存：优先硬链接（同分区零拷贝），失败再流式复制。
     */
    suspend fun putFile(key: String, source: File, expectedSize: Long? = source.length()): CachedFileResource =
        withContext(Dispatchers.IO) {
            val normalizedKey = key.trim()
            require(normalizedKey.isNotBlank()) { "cache key 不能为空" }
            require(source.isFile) { "源文件不存在" }
            if (expectedSize != null) {
                require(source.length() == expectedSize) { "缓存文件大小不匹配" }
            }
            rootDirectory.mkdirs()
            val target = fileFor(normalizedKey)
            if (target.exists()) target.delete()
            // 硬链接避免整文件复制；android.system.Os.link 自 API 21 可用（java.nio.file 需要 API 26，minSdk 是 24）。失败（跨分区等）回退复制。
            val linked = runCatching { android.system.Os.link(source.absolutePath, target.absolutePath) }.isSuccess
            if (linked) {
                runCatching { target.setLastModified(System.currentTimeMillis()) }
            } else {
                val temp = File(target.parentFile, "${target.name}.tmp")
                source.inputStream().use { input -> temp.outputStream().use { output -> input.copyTo(output, 64 * 1024) } }
                check(temp.renameTo(target)) { "写入缓存文件失败" }
            }
            evictIfNeeded()
            CachedFileResource(key = normalizedKey, localPath = target.absolutePath, size = target.length())
        }

    suspend fun getOrPut(
        key: String,
        expectedSize: Long? = null,
        loader: suspend () -> ByteArray,
    ): CachedFileResource {
        get(key = key, expectedSize = expectedSize)?.let { return it }
        return put(key = key, bytes = loader(), expectedSize = expectedSize)
    }

    suspend fun remove(key: String) {
        withContext(Dispatchers.IO) {
            key.trim().takeIf { it.isNotBlank() }?.let { fileFor(it).delete() }
        }
    }

    suspend fun clear() {
        withContext(Dispatchers.IO) {
            if (rootDirectory.exists()) {
                rootDirectory.deleteRecursively()
            }
            rootDirectory.mkdirs()
        }
    }

    suspend fun totalSize(): Long =
        withContext(Dispatchers.IO) {
            if (!rootDirectory.exists()) return@withContext 0L
            rootDirectory.walkTopDown().filter { it.isFile }.sumOf { it.length() }
        }

    /** 按类别统计占用（每个类别都有值，没有文件时为 0）。 */
    suspend fun categorySizes(): Map<StorageCategory, Long> =
        withContext(Dispatchers.IO) {
            val totals = StorageCategory.entries.associateWith { 0L }.toMutableMap()
            if (rootDirectory.exists()) {
                rootDirectory.walkTopDown().filter { it.isFile }.forEach { file ->
                    val category = StorageCategory.forFileName(file.name)
                    totals[category] = (totals[category] ?: 0L) + file.length()
                }
            }
            totals
        }

    /** 只清理某一类缓存文件；返回释放的字节数。 */
    suspend fun clearCategory(category: StorageCategory): Long =
        withContext(Dispatchers.IO) {
            if (!rootDirectory.exists()) return@withContext 0L
            var freed = 0L
            rootDirectory.walkTopDown().filter { it.isFile && StorageCategory.forFileName(it.name) == category }.forEach { file ->
                val size = file.length()
                if (file.delete()) freed += size
            }
            freed
        }

    private fun fileFor(key: String): File =
        File(rootDirectory, "${sha256(key)}${extensionFor(key)}")

    private fun File.isValid(expectedSize: Long?): Boolean {
        if (!exists() || !isFile) return false
        if (expectedSize != null) return length() == expectedSize
        return length() > 0L
    }

    private fun extensionFor(key: String): String {
        val lastSegment = key.substringAfterLast('/')
        val extension =
            lastSegment
                .substringAfterLast('.', missingDelimiterValue = "")
                .lowercase()
                .filter { it in 'a'..'z' || it in '0'..'9' }
                .take(12)
        return if (extension.isBlank()) ".bin" else ".$extension"
    }

    /** 超过 [maxTotalBytes] 时按 `lastModified` 淘汰最久未用文件至 85% 水位，跳过 `.tmp`。 */
    private fun evictIfNeeded() {
        val limit = maxTotalBytes ?: return
        if (limit <= 0L || !rootDirectory.exists()) return
        val files =
            rootDirectory
                .walkTopDown()
                .filter { it.isFile && !it.name.endsWith(".tmp") }
                .toList()
        var total = files.sumOf { it.length() }
        if (total <= limit) return
        val target = (limit * 85L) / 100L
        for (file in files.sortedBy { it.lastModified() }) {
            if (total <= target) break
            val size = file.length()
            if (file.delete()) total -= size
        }
    }

    private fun sha256(value: String): String {
        val digest = MessageDigest.getInstance("SHA-256").digest(value.toByteArray(Charsets.UTF_8))
        return digest.joinToString("") { "%02x".format(it) }
    }

    private companion object {
        const val ACCESS_TOUCH_INTERVAL_MS = 3_600_000L
    }
}
