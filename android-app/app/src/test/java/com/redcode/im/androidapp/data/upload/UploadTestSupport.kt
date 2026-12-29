package com.redcode.im.androidapp.data.upload

import com.redcode.im.androidapp.data.chat.DirectUploadSignature
import java.io.File
import java.io.RandomAccessFile
import java.security.MessageDigest
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicInteger
import kotlinx.coroutines.delay

/** 流式生成确定性内容的文件（不整体放入内存），用于任意大小的上传测试。 */
fun createPatternFile(directory: File, name: String, size: Long): File {
    val file = File(directory, name)
    file.outputStream().buffered(1 shl 16).use { out ->
        val chunk = ByteArray(1 shl 16) { (it * 31 + 7).toByte() }
        var remaining = size
        var salt = 0
        while (remaining > 0) {
            val n = minOf(remaining, chunk.size.toLong()).toInt()
            chunk[0] = (salt++).toByte()
            out.write(chunk, 0, n)
            remaining -= n
        }
    }
    return file
}

fun sha256Range(file: File, offset: Long, length: Long): String {
    val digest = MessageDigest.getInstance("SHA-256")
    RandomAccessFile(file, "r").use { raf ->
        raf.seek(offset)
        val buffer = ByteArray(1 shl 16)
        var remaining = length
        while (remaining > 0) {
            val n = raf.read(buffer, 0, minOf(remaining, buffer.size.toLong()).toInt())
            check(n > 0)
            digest.update(buffer, 0, n)
            remaining -= n
        }
    }
    return digest.digest().joinToString("") { "%02x".format(it) }
}

class MemoryResumeStore(var state: UploadResumeState? = null) : UploadResumeStore {
    var clearCount = 0
    override fun load(): UploadResumeState? = state
    override fun save(state: UploadResumeState) { this.state = state }
    override fun clear() { state = null; clearCount += 1 }
}

/**
 * 假的后端 + 对象存储：按 PUT 区间流式读取源文件（64KB 缓冲，从不整体加载），
 * 记录并发峰值、单片最大长度、每片 SHA-256，并支持按片注入失败。
 */
class FakeMultipartRemote(
    private val partSize: Long,
    private val fileSize: Long,
    private val key: String = "messages/room/files_x/test.bin",
    private val putDelayMs: Long = 20,
) : MultipartUploadRemote {
    val totalParts: Int = ((fileSize + partSize - 1) / partSize).toInt()
    val initiateCalls = AtomicInteger()
    val signCalls = ConcurrentHashMap<Int, AtomicInteger>()
    val putAttempts = ConcurrentHashMap<Int, AtomicInteger>()
    val commitCalls = ConcurrentHashMap<Int, String>()
    val abortedSessions = mutableListOf<String>()
    var completedParts: List<Pair<Int, String>>? = null
    val storedDigests = ConcurrentHashMap<Int, String>()
    private val inflight = AtomicInteger()
    @Volatile var peakConcurrency = 0
    @Volatile var maxRangeLength = 0L
    @Volatile var sessionStatus = 0
    @Volatile var sessionExists = true
    val uploadedAtServer = ConcurrentHashMap<Int, String>()

    /** 返回非空即为该次 put 抛出的异常（attempt 从 1 开始）。 */
    var failure: (partNumber: Int, attempt: Int) -> Throwable? = { _, _ -> null }

    /** 若设置，则该片 put 会一直挂起（用于取消测试）。 */
    var hangOnPart: Int? = null

    override suspend fun initiateMultipart(roomId: String, partType: String, filename: String?, contentType: String?, fileSize: Long, token: String): MultipartPlan {
        initiateCalls.incrementAndGet()
        return MultipartPlan("session-1", key, partSize, totalParts)
    }

    override suspend fun getMultipartSession(sessionId: String, token: String): MultipartSessionState? =
        if (!sessionExists) null else MultipartSessionState(sessionId, key, partSize, totalParts, sessionStatus, uploadedAtServer.toMap())

    override suspend fun signMultipartPart(sessionId: String, partNumber: Int, token: String): DirectUploadSignature {
        signCalls.getOrPut(partNumber) { AtomicInteger() }.incrementAndGet()
        return DirectUploadSignature(url = "https://cos.example/$key?partNumber=$partNumber", key = key)
    }

    override suspend fun commitMultipartPart(sessionId: String, partNumber: Int, etag: String, token: String) {
        commitCalls[partNumber] = etag
    }

    override suspend fun completeMultipart(sessionId: String, parts: List<Pair<Int, String>>, token: String) {
        completedParts = parts
    }

    override suspend fun abortMultipart(sessionId: String, token: String) {
        abortedSessions += sessionId
    }

    override suspend fun putFileRange(
        signature: DirectUploadSignature,
        file: File,
        offset: Long,
        length: Long,
        contentType: String?,
        onProgress: (Long) -> Unit,
    ): String? {
        val partNumber = signature.url.substringAfter("partNumber=").toInt()
        val attempt = putAttempts.getOrPut(partNumber) { AtomicInteger() }.incrementAndGet()
        maxRangeLength = maxOf(maxRangeLength, length)
        val now = inflight.incrementAndGet()
        peakConcurrency = maxOf(peakConcurrency, now)
        try {
            if (hangOnPart == partNumber) kotlinx.coroutines.awaitCancellation()
            // 分四段推进进度并让出，模拟真实上传的时间跨度。
            val steps = 4
            for (i in 1..steps) {
                delay(putDelayMs)
                onProgress(length * i / steps)
                if (i == 2) failure(partNumber, attempt)?.let { throw it }
            }
            storedDigests[partNumber] = sha256Range(file, offset, length)
            return "\"etag-$partNumber-$attempt\""
        } finally {
            inflight.decrementAndGet()
        }
    }
}
