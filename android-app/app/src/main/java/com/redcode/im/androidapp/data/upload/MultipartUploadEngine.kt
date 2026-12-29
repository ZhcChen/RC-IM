package com.redcode.im.androidapp.data.upload

import com.redcode.im.androidapp.network.NetworkFailure
import java.io.File
import java.io.IOException
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicLong
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull

/** 可重试的传输类失败：网络 IO、超时、限流、5xx，以及签名过期（对象存储返回 403）。 */
internal fun isRetryableUploadFailure(error: Throwable): Boolean =
    when (error) {
        is CancellationException -> false
        is NetworkFailure -> {
            val status = error.statusCode
            status == null || status == 403 || status == 408 || status == 425 || status == 429 || status >= 500
        }
        is IOException -> true
        else -> false
    }

/** 指数退避：base * 2^(retryIndex-1)，上限 [maxMs]。 */
fun defaultUploadBackoffMs(retryIndex: Int, baseMs: Long = 800L, maxMs: Long = 8_000L): Long =
    (baseMs shl (retryIndex - 1).coerceIn(0, 10)).coerceAtMost(maxMs)

/**
 * 带指数退避的重试执行器。[maxRetries] 为首次失败之后的最多重试次数（默认 3，即最多 4 次尝试）。
 * 取消与不可重试的失败立即抛出。
 */
internal suspend fun <T> retryingUpload(
    maxRetries: Int,
    backoff: suspend (retryIndex: Int) -> Unit,
    onRetry: (retryIndex: Int, error: Throwable) -> Unit = { _, _ -> },
    block: suspend (attempt: Int) -> T,
): T {
    var attempt = 0
    while (true) {
        try {
            return block(attempt)
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (error: Throwable) {
            if (attempt >= maxRetries || !isRetryableUploadFailure(error)) throw error
            attempt += 1
            onRetry(attempt, error)
            backoff(attempt)
        }
    }
}

data class MultipartUploadRequest(
    val roomId: String,
    val partType: String,
    val fileName: String,
    val contentType: String?,
    val file: File,
    val token: String,
)

/**
 * 流式分片上传状态机：
 * initiate（或按本地记录 GET session 续传）→ N 路并发（每片：签名 → 流式 PUT 文件区间 → commit）
 * → complete；取消时 abort 并清理续传记录；传输失败保留会话以便稍后续传。
 *
 * 内存：每路只持有 64KB 级别的传输缓冲，从不把分片或整文件读入内存。
 */
class MultipartUploadEngine(
    private val remote: MultipartUploadRemote,
    private val concurrency: Int = DEFAULT_CONCURRENCY,
    private val maxRetries: Int = DEFAULT_MAX_RETRIES,
    private val backoff: suspend (retryIndex: Int) -> Unit = { delay(defaultUploadBackoffMs(it)) },
    private val throttleIntervalMs: Long = 80L,
    private val clock: () -> Long = System::currentTimeMillis,
    private val onTrace: (String) -> Unit = {},
) {
    /**
     * @param onProgress 已确认字节 + 在途字节的汇总（节流、单调），最终以 (total, total) 结束。
     * @return 完成合并后的对象 key（调用方随后提交 attachments/commit）。
     */
    suspend fun upload(
        request: MultipartUploadRequest,
        resumeStore: UploadResumeStore? = null,
        onProgress: (sent: Long, total: Long) -> Unit = { _, _ -> },
    ): String {
        val file = request.file
        val fileSize = file.length()
        require(fileSize > 0L) { "empty file" }
        var plan: MultipartPlan? = null
        try {
            val doneParts = ConcurrentHashMap<Int, String>()
            plan = resolvePlan(request, fileSize, resumeStore, doneParts)
            val activePlan = plan
            val throttle = ProgressThrottle(minIntervalMs = throttleIntervalMs, now = clock, sink = onProgress)
            val confirmed = AtomicLong(0L)
            val inflight = AtomicLong(0L)
            doneParts.keys.forEach { confirmed.addAndGet(partLength(activePlan, fileSize, it)) }
            fun emit() = throttle.report((confirmed.get() + inflight.get()).coerceAtMost(fileSize), fileSize)
            emit()

            val pending = (1..activePlan.totalParts).filter { !doneParts.containsKey(it) }
            val queue = Channel<Int>(Channel.UNLIMITED)
            pending.forEach { queue.trySend(it) }
            queue.close()
            coroutineScope {
                repeat(concurrency.coerceIn(1, maxOf(1, pending.size))) {
                    launch {
                        for (partNumber in queue) {
                            val length = partLength(activePlan, fileSize, partNumber)
                            val offset = (partNumber - 1) * activePlan.partSize
                            val reported = AtomicLong(0L)
                            val etag =
                                retryingUpload(
                                    maxRetries = maxRetries,
                                    backoff = backoff,
                                    onRetry = { n, e -> onTrace("part=$partNumber retry=$n ${e.javaClass.simpleName}: ${e.message}") },
                                ) {
                                    // 每次尝试都重新取签名：覆盖签名过期（403）与长时间排队的情况。
                                    inflight.addAndGet(-reported.getAndSet(0L))
                                    val signature = remote.signMultipartPart(activePlan.sessionId, partNumber, request.token)
                                    val tag =
                                        remote.putFileRange(
                                            signature = signature,
                                            file = file,
                                            offset = offset,
                                            length = length,
                                            contentType = request.contentType,
                                        ) { written ->
                                            val bounded = written.coerceAtMost(length)
                                            inflight.addAndGet(bounded - reported.getAndSet(bounded))
                                            emit()
                                        }
                                    tag?.trim()?.takeIf { it.isNotEmpty() } ?: throw IOException("missing ETag for part $partNumber")
                                }
                            inflight.addAndGet(-reported.getAndSet(0L))
                            confirmed.addAndGet(length)
                            doneParts[partNumber] = etag
                            emit()
                            // commit 仅用于服务端续传记录；失败不影响本次合并（etag 由客户端在 complete 时带上）。
                            // 即使兄弟分片失败/被取消，也尽量把这一片已确认的事实记到服务端（短超时、不重试），
                            // 这样随后的续传不会重复发送已完成的分片。
                            withContext(NonCancellable) {
                                try {
                                    withTimeoutOrNull(COMMIT_GRACE_MS) {
                                        remote.commitMultipartPart(activePlan.sessionId, partNumber, etag, request.token)
                                    }
                                } catch (error: Exception) {
                                    onTrace("part=$partNumber commit-skipped ${error.javaClass.simpleName}: ${error.message}")
                                }
                            }
                        }
                    }
                }
            }
            retryingUpload(maxRetries = maxRetries, backoff = backoff) {
                remote.completeMultipart(
                    activePlan.sessionId,
                    doneParts.entries.sortedBy { it.key }.map { it.key to it.value },
                    request.token,
                )
            }
            resumeStore?.clear()
            throttle.report(fileSize, fileSize)
            return activePlan.key
        } catch (cancelled: CancellationException) {
            // 用户取消：中止对象存储端的分片并清理续传记录，避免遗留存储碎片。
            val sessionId = plan?.sessionId
            withContext(NonCancellable) {
                if (sessionId != null) {
                    runCatching { remote.abortMultipart(sessionId, request.token) }
                }
                resumeStore?.clear()
            }
            throw cancelled
        } catch (error: Throwable) {
            // 会话已失效（404/410 或已结束）时丢弃续传记录；其它失败保留会话，稍后重试可续传。
            if (error is NetworkFailure && (error.statusCode == 404 || error.statusCode == 410 || error.statusCode == 422)) {
                resumeStore?.clear()
            }
            throw error
        }
    }

    private suspend fun resolvePlan(
        request: MultipartUploadRequest,
        fileSize: Long,
        resumeStore: UploadResumeStore?,
        doneParts: MutableMap<Int, String>,
    ): MultipartPlan {
        val saved = resumeStore?.load()
        if (saved != null) {
            val unchanged = saved.fileSize == fileSize && saved.fileLastModified == request.file.lastModified()
            val session =
                if (unchanged) {
                    try {
                        remote.getMultipartSession(saved.sessionId, request.token)
                    } catch (cancelled: CancellationException) {
                        throw cancelled
                    } catch (error: Exception) {
                        onTrace("resume session lookup failed ${error.javaClass.simpleName}: ${error.message}")
                        null
                    }
                } else {
                    null
                }
            if (session != null && session.status == 0 && session.totalParts == saved.totalParts && session.partSize == saved.partSize) {
                doneParts.putAll(session.uploadedParts.filterKeys { it in 1..session.totalParts })
                onTrace("resume session=${session.sessionId} done=${doneParts.size}/${session.totalParts}")
                return MultipartPlan(session.sessionId, session.key.ifBlank { saved.key }, session.partSize, session.totalParts)
            }
            // 会话已结束/文件已变化：旧会话尽力 abort 后重新开始。
            runCatching { remote.abortMultipart(saved.sessionId, request.token) }
            resumeStore.clear()
        }
        val plan =
            retryingUpload(maxRetries = maxRetries, backoff = backoff) {
                remote.initiateMultipart(
                    roomId = request.roomId,
                    partType = request.partType,
                    filename = request.fileName,
                    contentType = request.contentType,
                    fileSize = fileSize,
                    token = request.token,
                )
            }
        resumeStore?.save(
            UploadResumeState(
                sessionId = plan.sessionId,
                key = plan.key,
                partSize = plan.partSize,
                totalParts = plan.totalParts,
                fileSize = fileSize,
                fileLastModified = request.file.lastModified(),
            ),
        )
        return plan
    }

    private fun partLength(plan: MultipartPlan, fileSize: Long, partNumber: Int): Long {
        val offset = (partNumber - 1) * plan.partSize
        return minOf(plan.partSize, fileSize - offset)
    }

    companion object {
        const val DEFAULT_CONCURRENCY = 3
        const val DEFAULT_MAX_RETRIES = 3
        private const val COMMIT_GRACE_MS = 3_000L
    }
}
