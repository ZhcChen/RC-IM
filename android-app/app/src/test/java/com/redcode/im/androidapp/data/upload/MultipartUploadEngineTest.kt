package com.redcode.im.androidapp.data.upload

import com.redcode.im.androidapp.network.NetworkFailure
import java.io.File
import java.io.IOException
import java.nio.file.Files
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Before
import org.junit.Test

@OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
class MultipartUploadEngineTest {
    private val mib = 1024L * 1024L
    private lateinit var dir: File

    @Before
    fun setUp() {
        dir = Files.createTempDirectory("mp-engine").toFile()
    }

    @After
    fun tearDown() {
        dir.deleteRecursively()
    }

    private fun request(file: File) =
        MultipartUploadRequest(roomId = "room", partType = "file", fileName = file.name, contentType = "application/zip", file = file, token = "t")

    private fun engine(
        remote: MultipartUploadRemote,
        backoffs: MutableList<Int> = mutableListOf(),
        concurrency: Int = 3,
        maxRetries: Int = 3,
        trace: MutableList<String> = mutableListOf(),
    ) = MultipartUploadEngine(
        remote = remote,
        concurrency = concurrency,
        maxRetries = maxRetries,
        backoff = { backoffs += it },
        throttleIntervalMs = 0L,
        onTrace = { trace += it },
    )

    @Test
    fun uploadsAllPartsWithThreeWayConcurrencyAndMonotonicProgress() = runTest {
        val size = 8 * mib * 5 + 123 // 6 parts, last is short
        val file = createPatternFile(dir, "a.zip", size)
        val remote = FakeMultipartRemote(partSize = 8 * mib, fileSize = size)
        val progress = mutableListOf<Pair<Long, Long>>()

        val key = engine(remote).upload(request(file), MemoryResumeStore()) { s, t -> progress += s to t }

        assertEquals("messages/room/files_x/test.bin", key)
        assertEquals(1, remote.initiateCalls.get())
        assertEquals(3, remote.peakConcurrency)
        assertEquals((1..6).toList(), remote.completedParts!!.map { it.first })
        assertEquals(6, remote.commitCalls.size)
        // 每片内容与源文件对应区间逐片一致，且单片不超过 part_size（流式读取区间，不整体加载）
        assertEquals(8 * mib, remote.maxRangeLength)
        for (n in 1..6) {
            val offset = (n - 1) * 8 * mib
            val len = minOf(8 * mib, size - offset)
            assertEquals(sha256Range(file, offset, len), remote.storedDigests[n])
        }
        // 进度：单调不减、最终 total/total、且只有一次最终回调
        assertTrue(progress.isNotEmpty())
        assertTrue(progress.zipWithNext().all { (a, b) -> b.first >= a.first })
        assertEquals(size to size, progress.last())
        assertEquals(1, progress.count { it.first == it.second })
        assertTrue(progress.all { it.second == size && it.first <= size })
    }

    @Test
    fun failedPartIsRetriedWithExponentialBackoffThenSucceeds() = runTest {
        val size = 20 * mib
        val file = createPatternFile(dir, "b.zip", size)
        val remote = FakeMultipartRemote(8 * mib, size)
        remote.failure = { part, attempt -> if (part == 2 && attempt <= 2) IOException("reset") else null }
        val backoffs = mutableListOf<Int>()
        val progress = mutableListOf<Long>()

        engine(remote, backoffs).upload(request(file), MemoryResumeStore()) { s, _ -> progress += s }

        assertEquals(listOf(1, 2), backoffs)
        assertEquals(3, remote.putAttempts[2]!!.get())
        // 每次尝试都重新取签名（覆盖签名过期）
        assertEquals(3, remote.signCalls[2]!!.get())
        assertEquals("\"etag-2-3\"", remote.completedParts!!.first { it.first == 2 }.second)
        // 重试期间汇总进度不回退
        assertTrue(progress.zipWithNext().all { (a, b) -> b >= a })
        assertEquals(size, progress.last())
    }

    @Test
    fun retriesAreCappedAtThreeAndSessionIsKeptForResume() = runTest {
        val size = 20 * mib
        val file = createPatternFile(dir, "c.zip", size)
        val remote = FakeMultipartRemote(8 * mib, size)
        remote.failure = { part, _ -> if (part == 1) NetworkFailure(statusCode = 503, message = "busy") else null }
        val store = MemoryResumeStore()
        val backoffs = mutableListOf<Int>()

        try {
            engine(remote, backoffs).upload(request(file), store)
            fail("expected failure")
        } catch (expected: NetworkFailure) {
            assertEquals(503, expected.statusCode)
        }

        assertEquals(4, remote.putAttempts[1]!!.get()) // 1 次 + 3 次重试
        assertEquals(listOf(1, 2, 3), backoffs)
        assertTrue("传输失败不 abort，保留会话以便续传", remote.abortedSessions.isEmpty())
        assertNotNull(store.state)
        assertNull(remote.completedParts)
    }

    @Test
    fun nonRetryableClientErrorFailsImmediately() = runTest {
        val size = 20 * mib
        val file = createPatternFile(dir, "d.zip", size)
        val remote = FakeMultipartRemote(8 * mib, size)
        remote.failure = { part, _ -> if (part == 1) NetworkFailure(statusCode = 400, message = "bad") else null }
        val backoffs = mutableListOf<Int>()
        try {
            engine(remote, backoffs).upload(request(file), MemoryResumeStore())
            fail("expected failure")
        } catch (expected: NetworkFailure) {
            assertEquals(400, expected.statusCode)
        }
        assertEquals(1, remote.putAttempts[1]!!.get())
        assertTrue(backoffs.isEmpty())
    }

    @Test
    fun expiredSignature403IsRetriedWithFreshSignature() = runTest {
        val size = 20 * mib
        val file = createPatternFile(dir, "e.zip", size)
        val remote = FakeMultipartRemote(8 * mib, size)
        remote.failure = { part, attempt -> if (part == 3 && attempt == 1) NetworkFailure(statusCode = 403, message = "expired") else null }

        engine(remote).upload(request(file), MemoryResumeStore())

        assertEquals(2, remote.signCalls[3]!!.get())
        assertEquals(2, remote.putAttempts[3]!!.get())
        assertNotNull(remote.completedParts)
    }

    @Test
    fun cancellingAbortsTheSessionAndClearsResumeState() = runTest {
        val size = 20 * mib
        val file = createPatternFile(dir, "f.zip", size)
        val remote = FakeMultipartRemote(8 * mib, size)
        remote.hangOnPart = 2
        val store = MemoryResumeStore()
        val job = launch { engine(remote).upload(request(file), store) }
        advanceTimeBy(1_000)

        job.cancel()
        advanceUntilIdle()

        assertEquals(listOf("session-1"), remote.abortedSessions)
        assertNull("取消后续传记录被清理", store.state)
        assertNull(remote.completedParts)
    }

    @Test
    fun resumesOnlyMissingPartsFromServerSession() = runTest {
        val size = 20 * mib // 3 parts
        val file = createPatternFile(dir, "g.zip", size)
        val remote = FakeMultipartRemote(8 * mib, size)
        remote.uploadedAtServer[1] = "\"old-1\""
        remote.uploadedAtServer[2] = "\"old-2\""
        val store =
            MemoryResumeStore(UploadResumeState("session-1", "messages/room/files_x/test.bin", 8 * mib, 3, size, file.lastModified()))
        val progress = mutableListOf<Long>()

        engine(remote).upload(request(file), store) { s, _ -> progress += s }

        assertEquals("续传不重新 initiate", 0, remote.initiateCalls.get())
        assertEquals(setOf(3), remote.putAttempts.keys.toSet())
        assertEquals(listOf("\"old-1\"", "\"old-2\"", "\"etag-3-1\""), remote.completedParts!!.map { it.second })
        // 已确认的 16MiB 计入起始进度，不会从 0 开始
        assertTrue(progress.first() >= 16 * mib)
        assertEquals(size, progress.last())
        assertNull(store.state)
    }

    @Test
    fun staleOrChangedSessionRestartsWithFreshInitiate() = runTest {
        val size = 20 * mib
        val file = createPatternFile(dir, "h.zip", size)

        val ended = FakeMultipartRemote(8 * mib, size).also { it.sessionStatus = 1 }
        val storeA = MemoryResumeStore(UploadResumeState("old-session", "k", 8 * mib, 3, size, file.lastModified()))
        engine(ended).upload(request(file), storeA)
        assertEquals(1, ended.initiateCalls.get())
        assertTrue(ended.abortedSessions.contains("old-session"))

        val changed = FakeMultipartRemote(8 * mib, size)
        val storeB = MemoryResumeStore(UploadResumeState("old-session", "k", 8 * mib, 3, size, file.lastModified() - 5_000))
        engine(changed).upload(request(file), storeB)
        assertEquals("文件已变化必须重新开始", 1, changed.initiateCalls.get())
        assertEquals(3, changed.putAttempts.size)
    }

    @Test
    fun sessionMissingOnServerFallsBackToNewSession() = runTest {
        val size = 20 * mib
        val file = createPatternFile(dir, "i.zip", size)
        val remote = FakeMultipartRemote(8 * mib, size).also { it.sessionExists = false }
        val store = MemoryResumeStore(UploadResumeState("gone", "k", 8 * mib, 3, size, file.lastModified()))
        engine(remote).upload(request(file), store)
        assertEquals(1, remote.initiateCalls.get())
        assertNotNull(remote.completedParts)
        assertFalse(remote.abortedSessions.contains("session-1"))
    }

    @Test
    fun concurrencyIsCappedByPartCount() = runTest {
        val size = 10 * mib // 2 parts
        val file = createPatternFile(dir, "j.zip", size)
        val remote = FakeMultipartRemote(8 * mib, size)
        engine(remote).upload(request(file), MemoryResumeStore())
        assertEquals(2, remote.peakConcurrency)
    }

    @Test
    fun backoffGrowsExponentiallyAndIsCapped() {
        assertEquals(800L, defaultUploadBackoffMs(1))
        assertEquals(1_600L, defaultUploadBackoffMs(2))
        assertEquals(3_200L, defaultUploadBackoffMs(3))
        assertEquals(8_000L, defaultUploadBackoffMs(6))
    }

    @Test
    fun completionWaitsForAllPartsWhenOneIsSlow() = runTest {
        val size = 20 * mib
        val file = createPatternFile(dir, "k.zip", size)
        val remote = FakeMultipartRemote(8 * mib, size)
        val gate = CompletableDeferred<Unit>()
        remote.failure = { _, _ -> null }
        val job = launch { engine(remote).upload(request(file), MemoryResumeStore()); gate.complete(Unit) }
        advanceTimeBy(30)
        assertFalse(gate.isCompleted)
        advanceUntilIdle()
        assertTrue(gate.isCompleted)
    }
}
