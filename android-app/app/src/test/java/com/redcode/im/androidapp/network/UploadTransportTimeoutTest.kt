package com.redcode.im.androidapp.network

import com.redcode.im.androidapp.crash.CrashLog
import com.redcode.im.androidapp.crash.InMemoryLogBuffer
import java.net.ServerSocket
import java.net.Socket
import java.time.Duration
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicLong
import kotlin.concurrent.thread
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import okhttp3.OkHttpClient
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 用本地 ServerSocket 验证上传专用超时（无新增依赖）。 */
class UploadTransportTimeoutTest {
    private val server = ServerSocket(0)
    private val sockets = mutableListOf<Socket>()
    private val release = CountDownLatch(1)

    @After
    fun tearDown() {
        release.countDown()
        sockets.forEach { runCatching { it.close() } }
        server.close()
    }

    private fun crashLog() = CrashLog(buffer = InMemoryLogBuffer(), logcatWriter = { _, _ -> })

    /** 模拟普通 JSON 请求的短超时 client：callTimeout 1s。 */
    private fun shortClient() = OkHttpClient.Builder().callTimeout(Duration.ofSeconds(1)).build()

    private fun transport(timeouts: UploadTimeouts) =
        JavaNetHttpTransport(client = shortClient(), uploadTimeouts = timeouts, crashLog = crashLog(), diagnostics = NetworkDiagnostics())

    private fun url() = "http://127.0.0.1:${server.localPort}/upload"

    /** 读完请求头后等待 [delayMs] 再返回 200；delayMs<0 表示永不响应。 */
    private fun serve(delayMs: Long) =
        thread(isDaemon = true) {
            val socket = server.accept().also { sockets += it }
            val input = socket.getInputStream()
            val buf = ByteArray(8192)
            var seen = ""
            while (!seen.contains("\r\n\r\n")) {
                val n = input.read(buf)
                if (n < 0) return@thread
                seen += String(buf, 0, n, Charsets.ISO_8859_1)
            }
            if (delayMs < 0) {
                release.await(30, TimeUnit.SECONDS)
                return@thread
            }
            Thread.sleep(delayMs)
            socket.getOutputStream().write("HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n".toByteArray())
            socket.getOutputStream().flush()
        }

    private fun uploadRequest(long: Boolean, onWritten: ((Long) -> Unit)? = null) =
        HttpRequest(
            method = HTTPMethod.PUT,
            url = url(),
            bodyBytes = ByteArray(64 * 1024),
            contentType = "application/octet-stream",
            onBytesWritten = onWritten,
            longRunning = long,
        )

    @Test
    fun uploadRequest_outlivesTheNormalCallTimeoutWhileNormalRequestDoesNot() =
        runBlocking {
            val worker = serve(delayMs = 1_500)
            val written = AtomicLong()
            val response =
                transport(UploadTimeouts(noProgress = Duration.ofSeconds(5), total = Duration.ofSeconds(20)))
                    .execute(uploadRequest(long = true) { written.set(it) })
            worker.join(5_000)
            assertEquals(200, response.statusCode)
            assertEquals(64L * 1024, written.get())
        }

    @Test
    fun normalRequest_keepsShortCallTimeout() =
        runBlocking {
            serve(delayMs = 1_500)
            val error = runCatching { transport(UploadTimeouts()).execute(uploadRequest(long = false)) }.exceptionOrNull()
            assertNotNull(error)
            assertEquals(NetworkErrorKind.Timeout, error!!.networkErrorPresentation()?.kind)
        }

    @Test
    fun noProgress_timesOutAsLocalizableTimeout() =
        runBlocking {
            serve(delayMs = -1)
            val error =
                runCatching {
                    transport(UploadTimeouts(noProgress = Duration.ofMillis(800), total = Duration.ofSeconds(20)))
                        .execute(uploadRequest(long = true))
                }.exceptionOrNull()
            assertNotNull(error)
            assertEquals(NetworkErrorKind.Timeout, error!!.networkErrorPresentation()?.kind)
        }

    @Test
    fun totalDeadline_capsAnUploadThatKeepsTheConnectionAlive() =
        runBlocking {
            serve(delayMs = 4_000)
            val startedAt = System.nanoTime()
            val error =
                runCatching {
                    transport(UploadTimeouts(noProgress = Duration.ofSeconds(10), total = Duration.ofMillis(800)))
                        .execute(uploadRequest(long = true))
                }.exceptionOrNull()
            val elapsedMs = (System.nanoTime() - startedAt) / 1_000_000
            assertNotNull(error)
            assertEquals(NetworkErrorKind.Timeout, error!!.networkErrorPresentation()?.kind)
            assertTrue("elapsed=$elapsedMs", elapsedMs < 3_500)
        }

    @Test
    fun coroutineCancellation_abortsTheInFlightUploadPromptly() =
        runBlocking {
            serve(delayMs = -1)
            val job =
                launch(Dispatchers.Default) {
                    transport(UploadTimeouts(noProgress = Duration.ofSeconds(30), total = Duration.ofSeconds(60)))
                        .execute(uploadRequest(long = true))
                }
            Thread.sleep(300)
            job.cancel()
            withTimeout(3_000) { job.join() }
            assertTrue(job.isCancelled)
        }
}
