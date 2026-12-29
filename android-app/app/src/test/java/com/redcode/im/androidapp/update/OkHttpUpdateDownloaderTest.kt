package com.redcode.im.androidapp.update

import java.io.File
import java.io.IOException
import java.io.OutputStream
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.util.concurrent.ConcurrentHashMap
import kotlin.concurrent.thread
import java.time.Duration
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicReference
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.asCoroutineDispatcher
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.After
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

/** 用 JDK 内置 HttpServer 验证流式下载、状态码、卡死超时与“不带 Authorization”。 */
class OkHttpUpdateDownloaderTest {
    @get:Rule
    val tmp = TemporaryFolder()

    private val server = ServerSocket(0, 50, InetAddress.getByName("127.0.0.1"))
    private val handlers = ConcurrentHashMap<String, (OutputStream) -> Unit>()
    private val sockets = java.util.Collections.synchronizedList(mutableListOf<Socket>())
    private val release = CountDownLatch(1)
    private val seenAuthorization = AtomicReference<String?>("unset")
    private val payload = ByteArray(300_000) { (it % 253).toByte() }

    @Before
    fun setUp() {
        thread(isDaemon = true) {
            while (!server.isClosed) {
                val socket = runCatching { server.accept() }.getOrNull() ?: break
                sockets += socket
                thread(isDaemon = true) { serve(socket) }
            }
        }
    }

    @After
    fun tearDown() {
        release.countDown()
        sockets.forEach { runCatching { it.close() } }
        runCatching { server.close() }
    }

    private fun serve(socket: Socket) {
        try {
            val reader = socket.getInputStream().bufferedReader(Charsets.ISO_8859_1)
            val requestLine = reader.readLine() ?: return
            val headers = mutableMapOf<String, String>()
            while (true) {
                val line = reader.readLine() ?: break
                if (line.isEmpty()) break
                val idx = line.indexOf(':')
                if (idx > 0) headers[line.substring(0, idx).trim().lowercase()] = line.substring(idx + 1).trim()
            }
            seenAuthorization.set(headers["authorization"])
            val path = requestLine.split(' ')[1]
            handlers[path]?.invoke(socket.getOutputStream())
        } catch (_: IOException) {
            // 客户端超时/取消后读写失败，忽略。
        } finally {
            runCatching { socket.close() }
        }
    }

    private fun url(path: String) = "http://127.0.0.1:${server.localPort}$path"

    private fun handle(
        path: String,
        block: (OutputStream) -> Unit,
    ) {
        handlers[path] = block
    }

    private fun OutputStream.head(
        status: String,
        length: Long?,
        extra: String = "",
    ) {
        val lengthHeader = if (length != null) "Content-Length: $length\r\n" else ""
        write("HTTP/1.1 $status\r\n${lengthHeader}${extra}Connection: close\r\n\r\n".toByteArray())
        flush()
    }

    @Test
    fun streamsBodyToTargetAndReportsProgressWithoutAuthorization() =
        runBlocking {
            handle("/ok") { out ->
                out.head("200 OK", payload.size.toLong())
                out.write(payload)
                out.flush()
            }
            val target = File(tmp.root, "app.apk.part")
            var lastReceived = 0L
            var lastTotal: Long? = null
            OkHttpUpdateDownloader(progressIntervalMillis = 0).download(url("/ok"), target) { received, total ->
                assertTrue(received >= lastReceived)
                lastReceived = received
                lastTotal = total
            }
            assertArrayEquals(payload, target.readBytes())
            assertEquals(payload.size.toLong(), lastReceived)
            assertEquals(payload.size.toLong(), lastTotal)
            assertNull(seenAuthorization.get())
        }

    @Test
    fun non200ThrowsHttpExceptionAndLeavesNoFile() =
        runBlocking {
            handle("/missing") { out -> out.head("404 Not Found", 0) }
            val target = File(tmp.root, "x.part")
            try {
                OkHttpUpdateDownloader().download(url("/missing"), target) { _, _ -> }
                fail("expected UpdateHttpException")
            } catch (error: UpdateHttpException) {
                assertEquals(404, error.statusCode)
            }
            assertFalse(target.exists())
        }

    @Test
    fun followsRedirectToSignedLinkWithoutAuthorization() =
        runBlocking {
            handle("/redirect") { out -> out.head("302 Found", 0, "Location: ${url("/ok2")}\r\n") }
            handle("/ok2") { out ->
                out.head("200 OK", 5)
                out.write("hello".toByteArray())
                out.flush()
            }
            val target = File(tmp.root, "r.part")
            OkHttpUpdateDownloader().download(url("/redirect"), target) { _, _ -> }
            assertEquals("hello", target.readText())
            assertNull(seenAuthorization.get())
        }

    @Test
    fun stalledBodyFailsAfterNoProgressTimeout() =
        runBlocking {
            handle("/stall") { out ->
                out.head("200 OK", 100_000)
                out.write(ByteArray(1000))
                out.flush()
                release.await(30, TimeUnit.SECONDS)
            }
            val downloader =
                OkHttpUpdateDownloader(
                    UpdateDownloadTimeouts(
                        connect = Duration.ofSeconds(2),
                        noProgress = Duration.ofMillis(600),
                        total = Duration.ofSeconds(20),
                    ),
                )
            val started = System.nanoTime()
            try {
                withTimeout(10_000) { downloader.download(url("/stall"), File(tmp.root, "s.part")) { _, _ -> } }
                fail("expected timeout")
            } catch (error: IOException) {
                // SocketTimeoutException 属于 IOException
            }
            val elapsedMs = (System.nanoTime() - started) / 1_000_000
            assertTrue("should fail near noProgress timeout, was ${elapsedMs}ms", elapsedMs < 8_000)
        }

    @Test
    fun slowButSteadyBodyIsCutOffByTotalTimeout() =
        runBlocking {
            handle("/drip") { out ->
                out.head("200 OK", 100_000)
                repeat(100) {
                    out.write(ByteArray(10))
                    out.flush()
                    Thread.sleep(100)
                }
            }
            val downloader =
                OkHttpUpdateDownloader(
                    UpdateDownloadTimeouts(
                        connect = Duration.ofSeconds(2),
                        noProgress = Duration.ofSeconds(5),
                        total = Duration.ofMillis(800),
                    ),
                )
            try {
                withTimeout(10_000) { downloader.download(url("/drip"), File(tmp.root, "d.part")) { _, _ -> } }
                fail("expected total timeout")
            } catch (error: IOException) {
                // callTimeout -> InterruptedIOException("timeout")
            }
        }

    @Test
    fun truncatedBodyIsReportedAsNetworkError() =
        runBlocking {
            handle("/short") { out ->
                out.head("200 OK", 10_000)
                out.write(ByteArray(100))
                out.flush()
                // 提前关闭连接：声明 10000 字节只给 100 字节（serve() 随后关闭 socket）。
            }
            try {
                OkHttpUpdateDownloader().download(url("/short"), File(tmp.root, "t.part")) { _, _ -> }
                fail("expected IOException")
            } catch (error: IOException) {
                assertFalse(error is UpdateStorageException)
            }
        }

    @Test
    fun unwritableTargetIsStorageError() =
        runBlocking {
            handle("/ok3") { out ->
                out.head("200 OK", 3)
                out.write("abc".toByteArray())
                out.flush()
            }
            val target = File(tmp.root, "no-such-dir/app.apk.part")
            try {
                OkHttpUpdateDownloader().download(url("/ok3"), target) { _, _ -> }
                fail("expected UpdateStorageException")
            } catch (error: UpdateStorageException) {
                // ok
            }
        }

    @Test
    fun cancellingTheCoroutineAbortsTheDownload() =
        runBlocking {
            val connected = CountDownLatch(1)
            handle("/hang") { out ->
                out.head("200 OK", 100_000)
                out.write(ByteArray(10))
                out.flush()
                connected.countDown()
                release.await(30, TimeUnit.SECONDS)
            }
            val job =
                async(Dispatchers.Default) {
                    OkHttpUpdateDownloader().download(url("/hang"), File(tmp.root, "c.part")) { _, _ -> }
                }
            assertTrue(connected.await(5, TimeUnit.SECONDS))
            withTimeout(5_000) { job.cancelAndJoin() }
            assertTrue(job.isCancelled)
            try {
                job.await()
            } catch (_: CancellationException) {
            }
        }

    /**
     * 回归（Windows 上 5 次 4 次失败）：阻塞读写占着唯一的 IO 线程时，取消也必须立刻关掉连接。
     * 旧实现把 `call.cancel()` 放在同一调度器上的旁路协程里，那个协程排在被阻塞线程后面永远轮不到。
     */
    @Test
    fun cancellingAbortsTheDownloadEvenWhenTheIoThreadIsBlocked() =
        runBlocking {
            val connected = CountDownLatch(1)
            handle("/hang-body") { out ->
                out.head("200 OK", 100_000)
                out.write(ByteArray(10))
                out.flush()
                connected.countDown()
                release.await(30, TimeUnit.SECONDS)
            }
            val executor = java.util.concurrent.Executors.newSingleThreadExecutor()
            try {
                val io = executor.asCoroutineDispatcher()
                val job =
                    async(Dispatchers.Default) {
                        OkHttpUpdateDownloader(ioDispatcher = io).download(url("/hang-body"), File(tmp.root, "d.part")) { _, _ -> }
                    }
                assertTrue(connected.await(5, TimeUnit.SECONDS))
                withTimeout(5_000) { job.cancelAndJoin() }
                assertTrue(job.isCancelled)
            } finally {
                executor.shutdownNow()
            }
        }

    @Test
    fun cancellingWhileWaitingForHeadersAbortsTheCall() =
        runBlocking {
            val requested = CountDownLatch(1)
            handle("/hang-head") { _ ->
                requested.countDown()
                release.await(30, TimeUnit.SECONDS)
            }
            val executor = java.util.concurrent.Executors.newSingleThreadExecutor()
            try {
                val io = executor.asCoroutineDispatcher()
                val job =
                    async(Dispatchers.Default) {
                        OkHttpUpdateDownloader(ioDispatcher = io).download(url("/hang-head"), File(tmp.root, "h.part")) { _, _ -> }
                    }
                assertTrue(requested.await(5, TimeUnit.SECONDS))
                withTimeout(5_000) { job.cancelAndJoin() }
                assertTrue(job.isCancelled)
                assertFalse(File(tmp.root, "h.part").exists())
            } finally {
                executor.shutdownNow()
            }
        }
}
