package com.redcode.im.androidapp.data.upload

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.crash.CrashLog
import com.redcode.im.androidapp.crash.InMemoryLogBuffer
import com.redcode.im.androidapp.data.chat.HttpChatRemoteDataSource
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.JavaNetHttpTransport
import com.redcode.im.androidapp.network.NetworkDiagnostics
import java.io.File
import java.nio.file.Files
import java.security.MessageDigest
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong
import java.util.concurrent.atomic.AtomicReference
import kotlin.concurrent.thread
import kotlinx.coroutines.runBlocking
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

/**
 * 用本地 ServerSocket 假对象存储 + 假后端，走真实的 OkHttp 传输与 HttpChatRemoteDataSource，
 * 验证 100MB 级数据的流式分片上传：内容逐片一致、并发 <=3 路、分片失败重试、且存活堆远小于文件大小。
 */
class MultipartStreamingIntegrationTest {
    private val mib = 1024L * 1024L
    private lateinit var dir: File
    private lateinit var server: MiniHttpServer
    private val partDigests = ConcurrentHashMap<Int, String>()
    private val partLengths = ConcurrentHashMap<Int, Long>()
    private val partAttempts = ConcurrentHashMap<Int, AtomicInteger>()
    private val inflight = AtomicInteger()
    private val peak = AtomicInteger()
    private val maxContentLength = AtomicLong()
    private val completeBody = AtomicReference<String>()
    private val commitCount = AtomicInteger()
    @Volatile private var failPartOnce: Int? = null
    private val partSize = 8 * mib

    @Before
    fun setUp() {
        dir = Files.createTempDirectory("mp-it").toFile()
        server = MiniHttpServer { req ->
            val path = req.path
            when {
                req.method == "POST" && path.endsWith("/attachments/multipart/initiate") -> {
                    val size = Regex("\"file_size\":(\\d+)").find(req.readBodyText())!!.groupValues[1].toLong()
                    val parts = ((size + partSize - 1) / partSize).toInt()
                    MiniResponse(200, """{"success":true,"key":"messages/r/files_1/big.zip","session_id":"s1","part_size":$partSize,"total_parts":$parts}""")
                }
                req.method == "POST" && path.endsWith("/parts/signature") -> {
                    val n = Regex("\"part_number\":(\\d+)").find(req.readBodyText())!!.groupValues[1]
                    MiniResponse(200, """{"success":true,"signature":{"url":"http://127.0.0.1:${server.port}/store/part/$n","method":"PUT","headers":{},"key":"k"}}""")
                }
                req.method == "PUT" && path.startsWith("/store/part/") -> handlePartPut(req, path.substringAfterLast('/').toInt())
                req.method == "POST" && path.endsWith("/parts/commit") -> {
                    req.readBodyText()
                    commitCount.incrementAndGet()
                    MiniResponse(200, """{"success":true,"message":"ok"}""")
                }
                req.method == "POST" && path.endsWith("/complete") -> {
                    completeBody.set(req.readBodyText())
                    MiniResponse(200, """{"success":true,"message":"ok"}""")
                }
                else -> MiniResponse(404, """{"message":"nope"}""")
            }
        }
    }

    @After
    fun tearDown() {
        server.close()
        dir.deleteRecursively()
    }

    private fun handlePartPut(req: MiniRequest, part: Int): MiniResponse {
        val attempt = partAttempts.getOrPut(part) { AtomicInteger() }.incrementAndGet()
        val now = inflight.incrementAndGet()
        peak.updateAndGet { maxOf(it, now) }
        try {
            maxContentLength.updateAndGet { maxOf(it, req.contentLength) }
            val digest = MessageDigest.getInstance("SHA-256")
            val buffer = ByteArray(64 * 1024)
            var total = 0L
            while (true) {
                val n = req.body.read(buffer)
                if (n < 0) break
                digest.update(buffer, 0, n)
                total += n
                if (failPartOnce == part && attempt == 1 && total > 1 * mib) {
                    // 弱网：中途返回 500 并断开连接
                    return MiniResponse(500, """{"message":"flaky"}""", close = true)
                }
            }
            partDigests[part] = digest.digest().joinToString("") { "%02x".format(it) }
            partLengths[part] = total
            return MiniResponse(200, "", mapOf("ETag" to "\"etag-$part\""))
        } finally {
            inflight.decrementAndGet()
        }
    }

    private fun uploader(): StreamingAttachmentUploader {
        val transport =
            JavaNetHttpTransport(crashLog = CrashLog(buffer = InMemoryLogBuffer(), logcatWriter = { _, _ -> }), diagnostics = NetworkDiagnostics())
        val env = RedCodeEnvironment("http://127.0.0.1:${server.port}", "ws://127.0.0.1:${server.port}/ws")
        val source = HttpChatRemoteDataSource(APIClient(env, transport))
        return StreamingAttachmentUploader(
            chat = source,
            multipart = source,
            engine = MultipartUploadEngine(source, backoff = {}, throttleIntervalMs = 80L),
            backoff = {},
        )
    }

    private fun usedMb(): Long {
        System.gc()
        val rt = Runtime.getRuntime()
        return (rt.totalMemory() - rt.freeMemory()) / mib
    }

    @Test
    fun uploads100MbStreamedInPartsWithoutLoadingTheFileIntoMemory() {
        val size = 100 * mib
        val file = createPatternFile(dir, "big.zip", size)
        val expectedParts = ((size + partSize - 1) / partSize).toInt() // 13
        val baseline = usedMb()
        val peakLiveRef = AtomicLong()
        val sampler = thread(isDaemon = true) {
            while (!Thread.currentThread().isInterrupted) {
                peakLiveRef.updateAndGet { maxOf(it, usedMb()) }
                try { Thread.sleep(50) } catch (_: InterruptedException) { return@thread }
            }
        }
        val progress = java.util.Collections.synchronizedList(mutableListOf<Pair<Long, Long>>())
        val startedAt = System.nanoTime()

        val key = runBlocking {
            uploader().upload("r", "tok", "file", "big.zip", "application/zip", file) { s, t -> progress += s to t }
        }

        val seconds = (System.nanoTime() - startedAt) / 1e9
        sampler.interrupt()
        sampler.join()
        val peakLive = peakLiveRef.get()
        println("INTEGRATION 100MB upload: ${"%.2f".format(seconds)}s, ${"%.1f".format(100 / seconds)} MB/s, peakLive=${peakLive}MB baseline=${baseline}MB parts=$expectedParts concurrency=${peak.get()} progressEvents=${progress.size}")

        assertEquals("messages/r/files_1/big.zip", key)
        assertEquals(expectedParts, partDigests.size)
        for (n in 1..expectedParts) {
            val offset = (n - 1) * partSize
            val len = minOf(partSize, size - offset)
            assertEquals("part $n length", len, partLengths[n])
            assertEquals("part $n content", sha256Range(file, offset, len), partDigests[n])
        }
        assertTrue("single request body <= part_size, was ${maxContentLength.get()}", maxContentLength.get() <= partSize)
        assertTrue("peak=${peak.get()}", peak.get() in 2..3)
        assertEquals(expectedParts, commitCount.get())
        assertTrue(completeBody.get().contains("\"part_number\":$expectedParts"))
        // 存活堆峰值远小于 100MB（整体加载会至少 +100MB）
        assertTrue("live heap grew ${peakLive - baseline}MB", peakLive - baseline < 40)
        // 进度：单调、节流、以 total 结束
        val sent = progress.map { it.first }
        assertTrue(sent.zipWithNext().all { (a, b) -> b >= a })
        assertEquals(size to size, progress.last())
        assertTrue("progress events=${progress.size}", progress.size <= (seconds * 12.5).toInt() + 5)
    }

    @Test
    fun flakyPartIsRetriedOverRealHttpAndFinalObjectIsIntact() {
        val size = 20 * mib
        val file = createPatternFile(dir, "flaky.zip", size)
        failPartOnce = 2

        runBlocking { uploader().upload("r", "tok", "file", "flaky.zip", "application/zip", file) { _, _ -> } }

        assertTrue("attempts=${partAttempts[2]!!.get()}", partAttempts[2]!!.get() >= 2)
        for (n in 1..3) {
            val offset = (n - 1) * partSize
            val len = minOf(partSize, size - offset)
            assertEquals(sha256Range(file, offset, len), partDigests[n])
        }
    }
}
